// platforms/stm32/uart_stm32.hpp
#pragma once
// Драйвер USART1/2/3 (STM32F103), стратегии Polling/Async/Dma. Автомат один:
// handleIrq() читает SR и двигает обмен, стратегия определяет только, кто его
// вызывает и кто завершает. Приём завершается по IDLE или заполнению буфера,
// передача — по TC (последний байт вышел из сдвигового регистра).
// DMA1: USART1 Ch4/5, USART2 Ch7/6, USART3 Ch2/1.
// Проверка: tests/host/test_stm32_hal.cpp и test_uart_multi.cpp.
#include "../../os/async/async_port.hpp"   // async::Strategy
#include "../../os/interfaces/iuart.hpp"
#include "../../os/interfaces/dma_manager.hpp"
#include "../../os/config/dma_config.hpp"

#include "stm32_regs.hpp"

namespace embed::stm32 {

// Номера каналов DMA для каждого USART (RM0008).
struct UartDmaMap {
    config::DmaRequest tx;
    config::DmaRequest rx;
};

// Один драйвер на все USART: отличаются база регистров, APB2/APB1, IRQ,
// частота и каналы DMA; автомат и стратегии общие.
struct Uart1Traits {
    static auto* reg() noexcept { return USART1; }
    static constexpr uint32_t irq = static_cast<uint32_t>(USART1_IRQn);
    static constexpr bool     apb2 = true;
    static constexpr uint32_t rcc_bit = RCC_APB2ENR_USART1EN;
    static constexpr uint32_t pclk = 72000000u;
    static constexpr config::DmaRequest kTxRequest = config::DmaRequest::Usart1Tx;
    static constexpr config::DmaRequest kRxRequest = config::DmaRequest::Usart1Rx;
};
struct Uart2Traits {
    static auto* reg() noexcept { return USART2; }
    static constexpr uint32_t irq = static_cast<uint32_t>(USART2_IRQn);
    static constexpr bool     apb2 = false;
    static constexpr uint32_t rcc_bit = RCC_APB1ENR_USART2EN;
    static constexpr uint32_t pclk = 36000000u;
    static constexpr config::DmaRequest kTxRequest = config::DmaRequest::Usart2Tx;
    static constexpr config::DmaRequest kRxRequest = config::DmaRequest::Usart2Rx;
};
struct Uart3Traits {
    static auto* reg() noexcept { return USART3; }
    static constexpr uint32_t irq = static_cast<uint32_t>(USART3_IRQn);
    static constexpr bool     apb2 = false;
    static constexpr uint32_t rcc_bit = RCC_APB1ENR_USART3EN;
    static constexpr uint32_t pclk = 36000000u;
    static constexpr config::DmaRequest kTxRequest = config::DmaRequest::Usart3Tx;
    static constexpr config::DmaRequest kRxRequest = config::DmaRequest::Usart3Rx;
};

template <typename Traits>
class UartDriver : public IUart<UartDriver<Traits>> {
public:
    static constexpr bool            kHasDma   = true;
    static constexpr Size            kMaxChunk = 0u;   // без ограничения блока
    // По умолчанию прерывания; DMA включается явно.
    static constexpr async::Strategy kDefaultStrategy = async::Strategy::Async;

    // Запросы DMA (RM0008) для арбитра каналов (dma_arbiter.hpp).
    static constexpr config::DmaRequest kTxRequest = Traits::kTxRequest;
    static constexpr config::DmaRequest kRxRequest = Traits::kRxRequest;

    using Base     = IUart<UartDriver<Traits>>;
    using Parity   = typename Base::Parity;
    using StopBits = typename Base::StopBits;

    // Конструктор от Base::Config не даёт срезать strategy при configure()
    // через интерфейс (IUart<UartDriver1>&).
    struct Config : Base::Config {
        async::Strategy strategy = kDefaultStrategy;

        Config() = default;
        Config(const typename Base::Config& base) noexcept : Base::Config(base) {}
    };

    static UartDriver& instance() noexcept {
        static UartDriver d;
        return d;
    }

    // Текущая стратегия; её читает async::UartPort для цикла ожидания.
    static async::Strategy strategy() noexcept { return instance().strategy_; }

    Status configure(const Config& cfg) noexcept {
        if (cfg.baudRate == 0u) return Status::InvalidArg;
        // Смена настроек (в т.ч. стратегии) на середине операции недопустима.
        if (tx_busy_ || rx_busy_) return Status::Busy;

        cfg_ = cfg;

        if constexpr (Traits::apb2) {
            RCC->APB2ENR |= Traits::rcc_bit;
        } else {
            RCC->APB1ENR |= Traits::rcc_bit;
        }

        // 8 бит данных, 1 стоп-бит, без чётности — базовый режим.
        uint32_t cr1 = USART_CR1_TE | USART_CR1_RE;
        switch (cfg.parity) {
            case Parity::Even: cr1 |= USART_CR1_PCE; break;
            case Parity::Odd:  cr1 |= USART_CR1_PCE | USART_CR1_PS; break;
            case Parity::None: break;
        }
        U()->CR1 = cr1;
        U()->CR2 = (cfg.stopBits == StopBits::Two) ? USART_CR2_STOP_1 : 0u;
        // Аппаратное управление потоком живёт в CR3, а не в CR1.
        U()->CR3 = cfg.flowControl
                    ? (USART_CR3_RTSE | USART_CR3_CTSE)
                    : 0u;

        const Status br = setBaudRate(cfg.baudRate);
        if (br != Status::Ok) return br;

        U()->CR1 |= USART_CR1_UE;      // включить USART

        // Стратегия применяется последней: прерывания должны видеть
        // настроенный периферийный блок.
        return selectStrategy(cfg.strategy);
    }

    Status open() noexcept {
        U()->CR1 |= USART_CR1_UE;
        return Status::Ok;
    }

    Status close() noexcept {
        (void)abort();                    // снять операции и освободить DMA
        U()->CR1 &= ~USART_CR1_UE;
        return Status::Ok;
    }

    Status ioctl(unsigned request, void* arg) noexcept {
        (void)request;
        (void)arg;
        return Status::NotSupported;
    }

    // Смена скорости на лету (пересчёт BRR).
    Status setBaudRate(uint32_t baud) noexcept {
        if (baud == 0u) return Status::InvalidArg;
        // USART1 — APB2 (72 МГц), USART2/3 — APB1 (36 МГц) при SYSCLK 72 МГц.
        const uint32_t pclk = Traits::pclk;
        U()->BRR = (pclk + baud / 2u) / baud;
        return Status::Ok;
    }

    // Переключить стратегию; требуется простой, иначе байты теряются между
    // двумя механизмами.
    Status selectStrategy(async::Strategy s) noexcept {
        if (s == async::Strategy::Dma && !kHasDma) return Status::NotSupported;
        if (tx_busy_ || rx_busy_) return Status::Busy;

        stopDma();                        // каналы освобождаются всегда

        U()->CR1 &= ~(USART_CR1_RXNEIE | USART_CR1_TXEIE |
                         USART_CR1_TCIE   | USART_CR1_IDLEIE);

        // NVIC нужен и DMA: завершение передачи приходит по TC из
        // USARTx_IRQHandler. В Polling он выключен.
        if (s == async::Strategy::Polling) {
            nvic_disable(static_cast<uint32_t>(Traits::irq));
        } else {
            nvic_enable(static_cast<uint32_t>(Traits::irq));
        }

        strategy_ = s;
        return Status::Ok;
    }

    // Опрос регистров: ни прерываний, ни DMA.
    Status usePolling() noexcept { return selectStrategy(async::Strategy::Polling); }
    // Прерывания RXNE/TXE/TC/IDLE.
    Status useInterrupts() noexcept { return selectStrategy(async::Strategy::Async); }
    // DMA1 Ch4 (TX) / Ch5 (RX).
    Status useDma() noexcept { return selectStrategy(async::Strategy::Dma); }

    // Привязать объект завершения (владелец — порт, async_port.hpp).
    Status setCompletion(async::completion& token) noexcept {
        pending_ = &token;
        return Status::Ok;
    }

    async::completion* pendingCompletion() noexcept { return pending_; }

    Status startWrite(const void* data, Size len) noexcept {
        if (pending_ == nullptr) return Status::Unavailable;
        if (data == nullptr || len == 0u) return Status::InvalidArg;
        if (tx_busy_) return Status::Busy;

        tx_buf_        = static_cast<const uint8_t*>(data);
        tx_len_        = len;
        tx_pos_        = 0u;
        tx_all_queued_ = false;
        tx_busy_       = true;

        switch (strategy_) {
            case async::Strategy::Dma: {
                // Канал занят или контроллера нет — возвращаем Busy.
                const Status st = startTxDma(len);
                if (st != Status::Ok) {
                    tx_busy_ = false;
                    return st;
                }
                return Status::Ok;
            }
            case async::Strategy::Async:
                // Байты отдаёт прерывание TXE; DR пуст, прерывание придёт
                // сразу после включения TXEIE.
                U()->CR1 |= USART_CR1_TXEIE;
                return Status::Ok;

            case async::Strategy::Polling:
            default:
                // Байты отдаст pollOnIrq().
                return Status::Ok;
        }
    }

    Status startRead(void* buffer, Size capacity) noexcept {
        if (pending_ == nullptr) return Status::Unavailable;
        if (buffer == nullptr || capacity == 0u) return Status::InvalidArg;
        if (rx_busy_) return Status::Busy;

        rx_buf_ = static_cast<uint8_t*>(buffer);
        rx_cap_ = capacity;
        rx_pos_ = 0u;
        rx_busy_ = true;

        // Сначала снимаем залипший IDLE от прошлой операции, иначе он
        // поднимет прерывание до первого байта.
        clearIdleFlag();

        switch (strategy_) {
            case async::Strategy::Dma: {
                const Status st = startRxDma(capacity);
                if (st != Status::Ok) {
                    rx_busy_ = false;
                    return st;
                }
                return Status::Ok;
            }
            case async::Strategy::Async:
                // RXNE — байты, IDLE — конец пачки (иначе read() ждал бы
                // заполнения буфера или таймаута).
                U()->CR1 |= USART_CR1_RXNEIE | USART_CR1_IDLEIE;
                return Status::Ok;

            case async::Strategy::Polling:
            default:
                return Status::Ok;
        }
    }

    Status abort() noexcept {
        U()->CR1 &= ~(USART_CR1_RXNEIE | USART_CR1_TXEIE |
                         USART_CR1_TCIE | USART_CR1_IDLEIE);
        stopDma();
        tx_busy_       = false;
        rx_busy_       = false;
        tx_all_queued_ = false;

        // Прерванная операция обязана завершиться, иначе ожидающий
        // проснётся только по таймауту.
        if (pending_ != nullptr) {
            async::completion* p = pending_;
            pending_ = nullptr;
            (void)p->post_error(Status::Aborted);
        }
        return Status::Ok;
    }

    // USARTx_IRQHandler (и pollOnIrq() для стратегии Polling).
    void onIrq() noexcept { handleIrq(); }
    void onRxIrq() noexcept { handleIrq(); }
    void onTxIrq() noexcept { handleIrq(); }
    void pollOnIrq() noexcept { handleIrq(); }

    void onErrorIrq(Status st) noexcept { failOperation(st); }

    // Вызывается из обработчика DMA (dmaTxCallback/dmaRxCallback).
    void onTxDmaComplete(Size n) noexcept {
        (void)n;
        tx_all_queued_ = true;
        U()->CR1 |= USART_CR1_TCIE;
        handleIrq();
    }
    void onRxDmaComplete(Size n) noexcept { finishRx(n); }

    // Все байты отданы в DR (драйвером или DMA) — осталось дождаться TC.
    bool txQueued() const noexcept { return tx_all_queued_; }
    // Приём обслуживает DMA (драйвер не читает DR).
    bool rxByDma() const noexcept { return rx_dma_active_; }

    static auto* U() noexcept { return Traits::reg(); }

private:
    // Сколько байт обработчик вычитывает из DR за один вызов.
    static constexpr unsigned kRxBurst = 64u;

    // Единственная точка, двигающая обмен.
    void handleIrq() noexcept {
        const uint32_t sr = U()->SR;

        // Ошибки раньше событий: пока ORE не снят, приёмный регистр
        // заблокирован.
        if ((sr & (USART_SR_ORE | USART_SR_FE | USART_SR_NE)) != 0u) {
            const bool dma_rx = rx_dma_active_;
            (void)static_cast<uint32_t>(U()->SR);
            // При активном DMA-RX DR принадлежит DMA: чтение украло бы
            // байт потока. Сначала снимаем операцию и останавливаем канал.
            if (!dma_rx) (void)static_cast<uint32_t>(U()->DR);    // ORE снимается чтением DR
            failOperation(Status::HardwareError);
            if (dma_rx) {
                // Канал уже остановлен — теперь DR свободен, снимаем флаги.
                (void)static_cast<uint32_t>(U()->SR);
                (void)static_cast<uint32_t>(U()->DR);
            }
            return;
        }

        // Приём: RXNE обслуживает драйвер, если нет DMA-RX. Вычитываем всё
        // пришедшее (иначе ORE); kRxBurst защищает от зацикливания.
        if (!rx_dma_active_) {
            for (unsigned guard = 0u; guard < kRxBurst; ++guard) {
                if ((U()->SR & USART_SR_RXNE) == 0u) break;

                const uint8_t b = static_cast<uint8_t>(U()->DR & 0xFFu);
                if (rx_busy_) {
                    if (rx_pos_ < rx_cap_) rx_buf_[rx_pos_++] = b;
                    if (rx_pos_ >= rx_cap_) {
                        finishRx(rx_pos_);
                        return;
                    }
                }
            }
        }

        // Конец пачки (IDLE) проверяется после вычитывания DR, чтобы
        // последний байт попал в буфер; read(64) на 4 байтах вернёт 4.
        if ((sr & USART_SR_IDLE) != 0u) {
            if (rx_dma_active_) {
                // Считаем принятое до остановки канала: после stopRxDma
                // rxReceived() уже не увидит остаток DMA.
                const Size dma_got = rxReceived();
                stopRxDma();
                // Канал остановлен — DR снова можно читать без кражи байта
                // у DMA. Забираем байт, если он успел прийти, и снимаем IDLE.
                Size got = dma_got;
                while (got < rx_cap_ && (U()->SR & USART_SR_RXNE) != 0u) {
                    rx_buf_[got++] = static_cast<uint8_t>(U()->DR & 0xFFu);
                }
                if ((U()->SR & USART_SR_IDLE) != 0u) {
                    (void)static_cast<uint32_t>(U()->SR);
                    (void)static_cast<uint32_t>(U()->DR);         // RXNE пуст — байт не потерян
                }
                if (got > 0u) {
                    finishRx(got);
                    return;
                }
                // IDLE до первого байта: канал перезапускаем, иначе приём
                // навсегда остался бы без DMA.
                if (startRxDma(rx_cap_) != Status::Ok) {
                    finishRxError(Status::HardwareError);
                }
                return;
            }
            (void)static_cast<uint32_t>(U()->SR);
            (void)static_cast<uint32_t>(U()->DR);
            if (rx_busy_) {
                const Size got = rxReceived();
                if (got > 0u) {
                    finishRx(got);
                    return;
                }
            }
        }

        // Передача: DR пишет драйвер, только если нет DMA-TX.
        if (!tx_dma_active_ && tx_busy_ && !tx_all_queued_ &&
            tx_pos_ < tx_len_ && (sr & USART_SR_TXE) != 0u) {
            U()->DR = tx_buf_[tx_pos_++];
            if (tx_pos_ >= tx_len_) {
                tx_all_queued_ = true;
                if (strategy_ == async::Strategy::Async) {
                    // Все байты отданы: TXE больше не нужен, ждём TC.
                    U()->CR1 &= ~USART_CR1_TXEIE;
                    U()->CR1 |=  USART_CR1_TCIE;
                }
            }
        }

        // TC читается заново: запись в DR выше сбрасывает TC, а sr снят до
        // неё; со старым значением передача завершилась бы рано.
        const uint32_t sr_now = U()->SR;
        if (tx_busy_ && tx_all_queued_ && (sr_now & USART_SR_TC) != 0u) {
            finishTx(tx_len_);
        }
    }

    // Снять IDLE: по RM0008 чтением SR, затем DR (только если флаг стоит).
    void clearIdleFlag() noexcept {
        if ((U()->SR & USART_SR_IDLE) == 0u) return;
        // RXNE означает, что в DR лежит принятый байт: чтение DR ради
        // снятия IDLE молча уничтожило бы его. При активном DMA DR вообще
        // принадлежит каналу. В этих случаях флаг снимает обработчик после
        // того, как байт забран в буфер.
        if ((U()->SR & USART_SR_RXNE) != 0u) return;
        if (rx_dma_active_) return;
        (void)static_cast<uint32_t>(U()->SR);
        (void)static_cast<uint32_t>(U()->DR);
    }

    // Сколько байт принято: у DMA capacity - CNDTR, у драйвера rx_pos_.
    Size rxReceived() const noexcept {
        if (!rx_dma_active_ || !rx_dma_.valid()) return rx_pos_;
        const Size left = platform_dma_bytes_remaining(rx_dma_.id());
        return (rx_cap_ > left) ? (rx_cap_ - left) : 0u;
    }

    void finishTx(Size n) noexcept {
        stopTxDma();
        U()->CR1 &= ~(USART_CR1_TXEIE | USART_CR1_TCIE);
        tx_busy_       = false;
        tx_all_queued_ = false;
        post(Status::Ok, n);
    }

    void finishRx(Size n) noexcept {
        stopRxDma();
        U()->CR1 &= ~(USART_CR1_RXNEIE | USART_CR1_IDLEIE);
        rx_busy_ = false;
        post(Status::Ok, n);
    }

    // Ошибка приёма/передачи: снимаем операцию и сообщаем статус.
    void failOperation(Status st) noexcept {
        U()->CR1 &= ~(USART_CR1_RXNEIE | USART_CR1_TXEIE |
                         USART_CR1_TCIE   | USART_CR1_IDLEIE);
        stopDma();
        tx_busy_       = false;
        rx_busy_       = false;
        tx_all_queued_ = false;
        post(st, 0u);
    }

    void post(Status st, Size n) noexcept {
        async::completion* p = pending_;
        pending_ = nullptr;
        if (p == nullptr) return;
        if (st == Status::Ok) (void)p->post_ok(n);
        else                  (void)p->post_error(st);
    }

    Status startTxDma(Size len) noexcept {
        DmaManager& mgr = DmaManager::instance();
        if (!mgr.is_initialized() && mgr.init() != Status::Ok) return Status::Fault;

        DmaChannel ch;
        if (mgr.acquire(kTxRequest, ch) != Status::Ok) {
            return Status::Busy;
        }

        const dma::BufferConfig buf{
            const_cast<uint8_t*>(tx_buf_),
            len,
            true,
        };
        Status st = ch.configureMemToPeriph(kTxRequest, buf,
                                            dma::TransferSize::Byte,
                                            dma::Priority::Medium,
                                            dma::Trigger::Hardware,
                                            dma::BurstMode::Single);
        if (st != Status::Ok) { (void)mgr.release(ch); return st; }

        st = ch.setCallback(&dmaTxCallback, this);
        if (st != Status::Ok) { (void)mgr.release(ch); return st; }

        tx_dma_        = ch;
        tx_dma_active_ = true;

        U()->CR1 &= ~USART_CR1_TCIE;   // TC прошлой передачи не наш
        U()->CR3 |= USART_CR3_DMAT;

        st = ch.start();
        if (st != Status::Ok) { stopTxDma(); return st; }
        return Status::Ok;
    }

    Status startRxDma(Size len) noexcept {
        DmaManager& mgr = DmaManager::instance();
        if (!mgr.is_initialized() && mgr.init() != Status::Ok) return Status::Fault;

        DmaChannel ch;
        if (mgr.acquire(kRxRequest, ch) != Status::Ok) {
            return Status::Busy;
        }

        const dma::BufferConfig buf{ rx_buf_, len, true };
        Status st = ch.configurePeriphToMem(kRxRequest, buf,
                                            dma::TransferSize::Byte,
                                            dma::Priority::Medium,
                                            dma::Trigger::Hardware,
                                            dma::BurstMode::Single);
        if (st != Status::Ok) { (void)mgr.release(ch); return st; }

        st = ch.setCallback(&dmaRxCallback, this);
        if (st != Status::Ok) { (void)mgr.release(ch); return st; }

        rx_dma_        = ch;
        rx_dma_active_ = true;

        U()->CR3 |= USART_CR3_DMAR;
        // IDLE нужен и на DMA-приёме: буфер обычно больше пакета, и без
        // признака «линия замолчала» операция ждала бы заполнения буфера.
        U()->CR1 |= USART_CR1_IDLEIE;

        st = ch.start();
        if (st != Status::Ok) { stopRxDma(); return st; }
        return Status::Ok;
    }

    void stopTxDma() noexcept {
        U()->CR3 &= ~USART_CR3_DMAT;
        U()->CR1 &= ~USART_CR1_TCIE;
        tx_dma_active_ = false;
        if (tx_dma_.valid()) {
            // Сначала гасим канал (EN=0), потом отпускаем ссылку: иначе он
            // среагирует на запрос другой периферии.
            (void)tx_dma_.stop();
            (void)DmaManager::instance().release(tx_dma_);
            tx_dma_ = DmaChannel{};
        }
    }

    void stopRxDma() noexcept {
        U()->CR3 &= ~USART_CR3_DMAR;
        rx_dma_active_ = false;
        if (rx_dma_.valid()) {
            (void)rx_dma_.stop();
            (void)DmaManager::instance().release(rx_dma_);
            rx_dma_ = DmaChannel{};
        }
    }

    void stopDma() noexcept {
        stopTxDma();
        stopRxDma();
    }

    // Контекст — DmaCallbackContext (dma_manager.hpp): драйвер в поле user.
    static void dmaTxCallback(void* ctx) noexcept {
        const auto* c = static_cast<const DmaCallbackContext*>(ctx);
        if (c == nullptr) return;
        auto* self = static_cast<UartDriver<Traits>*>(c->user);
        if (self == nullptr) return;
        if (c->result != Status::Ok) {
            self->failOperation(Status::HardwareError);
            return;
        }
        // DMA закончился, но последний байт может быть в сдвиговом регистре:
        // завершаем по прерыванию TC.
        self->tx_all_queued_ = true;
        U()->CR1 |= USART_CR1_TCIE;
        self->handleIrq();
    }

    static void dmaRxCallback(void* ctx) noexcept {
        const auto* c = static_cast<const DmaCallbackContext*>(ctx);
        if (c == nullptr) return;
        auto* self = static_cast<UartDriver<Traits>*>(c->user);
        if (self == nullptr) return;
        if (c->result != Status::Ok) {
            self->finishRxError(Status::HardwareError);
            return;
        }
        // Буфер заполнен полностью: остаток CNDTR равен нулю.
        self->finishRx(self->rxReceived());
    }

    void finishRxError(Status st) noexcept {
        stopRxDma();
        U()->CR1 &= ~(USART_CR1_RXNEIE | USART_CR1_IDLEIE);
        rx_busy_ = false;
        post(st, 0u);
    }

        static void nvic_enable(uint32_t irqn) noexcept {
        NVIC->ISER[irqn >> 5u] = (1UL << (irqn & 0x1Fu));
    }
    static void nvic_disable(uint32_t irqn) noexcept {
        NVIC->ICER[irqn >> 5u] = (1UL << (irqn & 0x1Fu));
    }

    Config cfg_{};
    async::Strategy strategy_ = kDefaultStrategy;
    async::completion* pending_ = nullptr;

    const uint8_t* tx_buf_ = nullptr;
    Size tx_len_ = 0u;
    Size tx_pos_ = 0u;
    bool tx_busy_ = false;

    uint8_t* rx_buf_ = nullptr;
    Size rx_cap_ = 0u;
    Size rx_pos_ = 0u;
    bool rx_busy_ = false;

    DmaChannel tx_dma_{};
    DmaChannel rx_dma_{};
    bool tx_dma_active_ = false;
    bool rx_dma_active_ = false;
    /// Все байты отданы в DR: осталось дождаться TC.
    bool tx_all_queued_ = false;
};

using UartDriver1 = UartDriver<Uart1Traits>;
using UartDriver2 = UartDriver<Uart2Traits>;
using UartDriver3 = UartDriver<Uart3Traits>;

} // namespace embed::stm32
