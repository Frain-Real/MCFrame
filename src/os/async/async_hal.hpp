#pragma once
// Мост «драйвер интерфейса -> AsyncPort»: AsyncPort требует статических методов HAL,
// адаптер обращается к единственному экземпляру драйвера (Driver::instance()).

#include "async_port.hpp"
#include "../interfaces/ii2c.hpp"
#include "../interfaces/iuart.hpp"
#include "../interfaces/dma_arbiter.hpp"

#include <type_traits>

namespace embed::async {


/// Есть ли у драйвера запросы DMA (kTxRequest/kRxRequest) — нужно арбитру каналов.
template <typename Driver, typename = void>
struct HasDmaRequests : std::false_type {};

template <typename Driver>
struct HasDmaRequests<Driver, std::void_t<decltype(Driver::kTxRequest)>>
    : std::true_type {};


/// Адаптер UART-драйвера к AsyncPort. Driver объявляет instance(), kHasDma и
/// strategy() либо kStrategy; наличие операций проверяется на этапе компиляции.
template <typename Driver>
class UartPort : public AsyncPort<UartPort<Driver>> {
    using Base = AsyncPort<UartPort<Driver>>;

public:
    static Driver& driver() noexcept { return Driver::instance(); }

    static Strategy strategy() noexcept { return DriverStrategy<Driver>::get(); }

    static constexpr Size max_chunk() noexcept { return Driver::kMaxChunk; }

    static void cancel_transfer() noexcept { (void)driver().abort(); }

/// Опрос регистров для Polling; вызывается в цикле ожидания.
    static void poll_on_irq() noexcept { driver().pollOnIrq(); }

    static Status startWrite(completion& c, const void* data, Size len) noexcept {
        driver().setCompletion(c);
        return driver().startWrite(data, len);
    }

    static Status startRead(completion& c, void* buf, Size cap) noexcept {
        driver().setCompletion(c);
        return driver().startRead(buf, cap);
    }


/// Дождаться готовности линии.
    Status waitReady(uint32_t timeout_ms = 0u) noexcept {
        (void)timeout_ms;
        return Status::Ok;
    }

// Через арбитр каналов DMA: работа встаёт в очередь, если канал занят другим интерфейсом
// (USART1_TX и I2C2_TX делят DMA1 Ch4). Требуется Strategy::Dma.

/// Отправить буфер через арбитр; timeout_ms включает ожидание канала (0 — без ограничения).
    Status writeQueued(const void* data, Size len, uint32_t timeout_ms = 0u) noexcept {
        if (data == nullptr || len == 0u) return Status::InvalidArg;
        if constexpr (!HasDmaRequests<Driver>::value) {
            return Status::NotSupported;      // у драйвера нет DMA-запросов
        } else {
            if (strategy() != Strategy::Dma) return Status::NotSupported;

            WriteCtx ctx{ &driver(), data, len };
            Size done = 0u;
            return DmaArbiter::instance().run(
                makeJob(Driver::kTxRequest, config::DmaRequest::None, &ctx,
                        &WriteCtx::start, &WriteCtx::cancel),
                timeout_ms, done);
        }
    }

/// Принять буфер через арбитр каналов.
    Status readQueued(void* buf, Size capacity, Size& bytes_read,
                      uint32_t timeout_ms = 0u) noexcept {
        bytes_read = 0u;
        if (buf == nullptr || capacity == 0u) return Status::InvalidArg;
        if constexpr (!HasDmaRequests<Driver>::value) {
            return Status::NotSupported;
        } else {
            if (strategy() != Strategy::Dma) return Status::NotSupported;

            ReadCtx ctx{ &driver(), buf, capacity };
            Size done = 0u;
            const Status st = DmaArbiter::instance().run(
                makeJob(Driver::kRxRequest, config::DmaRequest::None, &ctx,
                        &ReadCtx::start, &ReadCtx::cancel),
                timeout_ms, done);
            bytes_read = done;
            return st;
        }
    }

private:
/// Параметры арбитра: живут на стеке, run() не возвращается раньше завершения работы.
    struct WriteCtx {
        Driver*     drv;
        const void* data;
        Size        len;

        static Status start(void* ctx, completion& token) noexcept {
            auto* c = static_cast<WriteCtx*>(ctx);
            (void)c->drv->setCompletion(token);
            return c->drv->startWrite(c->data, c->len);
        }
        static void cancel(void* ctx) noexcept {
            (void)static_cast<WriteCtx*>(ctx)->drv->abort();
        }
    };

    struct ReadCtx {
        Driver* drv;
        void*   buf;
        Size    capacity;

        static Status start(void* ctx, completion& token) noexcept {
            auto* c = static_cast<ReadCtx*>(ctx);
            (void)c->drv->setCompletion(token);
            return c->drv->startRead(c->buf, c->capacity);
        }
        static void cancel(void* ctx) noexcept {
            (void)static_cast<ReadCtx*>(ctx)->drv->abort();
        }
    };

    static DmaJob makeJob(config::DmaRequest tx, config::DmaRequest rx, void* ctx,
                          DmaStartFn start, DmaCancelFn cancel) noexcept {
        DmaJob job{};
        job.tx     = tx;
        job.rx     = rx;
        job.owner  = &driver();
        job.start  = start;
        job.cancel = cancel;
        job.ctx    = ctx;
        return job;
    }
};


/// Адаптер I2C-драйвера к AsyncPort. Driver объявляет instance(), kHasDma и
/// strategy() либо kStrategy.
template <typename Driver>
class I2cPort : public AsyncPort<I2cPort<Driver>, 100u> {
    using Base = AsyncPort<I2cPort<Driver>, 100u>;
    using Address = typename Driver::Address;

public:
    static Driver& driver() noexcept { return Driver::instance(); }

    static Strategy strategy() noexcept { return DriverStrategy<Driver>::get(); }

    static constexpr Size max_chunk() noexcept { return Driver::kMaxChunk; }

    static void cancel_transfer() noexcept { (void)driver().abort(); }

    static void poll_on_irq() noexcept { driver().pollOnIrq(); }

// Методы с адресом скрывают read/write базового AsyncPort: адрес обязателен для I2C.

/// Базовая реализация не используется: адрес передаётся через поле порта.
    static Status startWrite(completion& c, const void* data, Size len) noexcept {
        driver().setCompletion(c);
        return driver().startWrite(current_address_, data, len);
    }

    static Status startRead(completion& c, void* buf, Size cap) noexcept {
        driver().setCompletion(c);
        return driver().startRead(current_address_, buf, cap);
    }

// Операции с адресом не идут через AsyncPort::transfer(); для Polling опрос подключается вручную.

/// Опрос интерфейса в цикле ожидания (только Polling).
    static void arm_poll(completion& token) noexcept {
        if (strategy() == Strategy::Polling) {
            token.set_poll(&poll_once, nullptr);
        }
    }

    Status write(Address addr, const void* data, Size len, Size& written,
                 uint32_t timeout_ms = 0u) noexcept {
        written = 0u;
        if (data == nullptr || len == 0u) return Status::InvalidArg;

        completion token;
        token.reset(timeout_ms == 0u ? WaitPolicy::Forever : WaitPolicy::Timeout,
                    timeout_ms);
        arm_poll(token);
        if (driver().setCompletion(token) != Status::Ok) return Status::Fault;

        token.begin();
        const Status st = driver().startWrite(addr, data, len);
        if (st != Status::Ok) { (void)token.post_error(st); return st; }

        (void)token.wait();
        written = token.transferred();
        release_if_pending(token);
        return token.status();
    }

    Status read(Address addr, void* buffer, Size len, Size& bytes_read,
                uint32_t timeout_ms = 0u) noexcept {
        bytes_read = 0u;
        if (buffer == nullptr || len == 0u) return Status::InvalidArg;

        completion token;
        token.reset(timeout_ms == 0u ? WaitPolicy::Forever : WaitPolicy::Timeout,
                    timeout_ms);
        arm_poll(token);
        if (driver().setCompletion(token) != Status::Ok) return Status::Fault;

        token.begin();
        const Status st = driver().startRead(addr, buffer, len);
        if (st != Status::Ok) { (void)token.post_error(st); return st; }

        (void)token.wait();
        bytes_read = token.transferred();
        release_if_pending(token);
        return token.status();
    }

/// Прочитать регистр: запись адреса, повторный START, чтение.
/// Объект завершения — член порта: драйвер завершит операцию позже.
    Status readRegister(Address addr, uint8_t reg, uint8_t& value,
                           uint32_t timeout_ms = 0u) noexcept {
        token_arena_.reset(timeout_ms == 0u ? WaitPolicy::Forever
                                            : WaitPolicy::Timeout,
                           timeout_ms);
        arm_poll(token_arena_);
        if (driver().setCompletion(token_arena_) != Status::Ok) return Status::Fault;

        token_arena_.begin();
        const Status st = driver().startWriteRead(addr, &reg, 1u, &value, 1u);
        if (st != Status::Ok) { (void)token_arena_.post_error(st); return st; }

        (void)token_arena_.wait();
        release_if_pending(token_arena_);
        return token_arena_.status();
    }

/// Записать регистр.
    Status writeRegister(Address addr, uint8_t reg, uint8_t value,
                            uint32_t timeout_ms = 0u) noexcept {
        const uint8_t buf[2] = { reg, value };
        Size written = 0u;
        return write(addr, buf, 2u, written, timeout_ms);
    }

/// Сканирование шины: found[a] — устройство ответило.
    Status scan(bool (&found)[128], uint32_t per_addr_timeout_ms = 5u) noexcept {
        for (unsigned i = 0u; i < 128u; ++i) found[i] = false;

        Size dummy = 0u;
        for (uint8_t a = 1u; a < 0x78u; ++a) {
            const Address addr{a};
            const uint8_t probe = 0u;
            const Status st = write(addr, &probe, 1u, dummy, per_addr_timeout_ms);
            if (st == Status::Ok) found[a] = true;
        }
        return Status::Ok;
    }

/// Освободить шину после сбоя (9 тактов SCL + STOP).
    Status recover() noexcept { return driver().recover(); }

// Через арбитр каналов: работа встаёт в очередь; требуется Strategy::Dma.

/// Записать данные через арбитр каналов.
    Status writeQueued(Address addr, const void* data, Size len,
                       uint32_t timeout_ms = 0u) noexcept {
        if (data == nullptr || len == 0u || !addr.valid()) return Status::InvalidArg;
        if constexpr (!HasDmaRequests<Driver>::value) {
            return Status::NotSupported;
        } else {
            if (strategy() != Strategy::Dma) return Status::NotSupported;

            WriteCtx ctx{ &driver(), addr, data, len };
            Size done = 0u;
            return DmaArbiter::instance().run(
                makeJob(Driver::kTxRequest, config::DmaRequest::None, &ctx,
                        &WriteCtx::start, &WriteCtx::cancel),
                timeout_ms, done);
        }
    }

/// Записать регистр через арбитр (адрес, значение).
    Status writeRegisterQueued(Address addr, uint8_t reg, uint8_t value,
                               uint32_t timeout_ms = 0u) noexcept {
        if constexpr (!HasDmaRequests<Driver>::value) {
            return Status::NotSupported;
        } else {
// Буфер находится в контексте работы и живёт до её завершения.
            RegisterWriteCtx ctx{ &driver(), addr, reg, value };
            Size done = 0u;
            return DmaArbiter::instance().run(
                makeJob(Driver::kTxRequest, config::DmaRequest::None, &ctx,
                        &RegisterWriteCtx::start, &RegisterWriteCtx::cancel),
                timeout_ms, done);
        }
    }

/// Прочитать данные через арбитр каналов.
    Status readQueued(Address addr, void* buffer, Size len, Size& bytes_read,
                      uint32_t timeout_ms = 0u) noexcept {
        bytes_read = 0u;
        if (buffer == nullptr || len == 0u || !addr.valid()) return Status::InvalidArg;
        if constexpr (!HasDmaRequests<Driver>::value) {
            return Status::NotSupported;
        } else {
            if (strategy() != Strategy::Dma) return Status::NotSupported;

            ReadCtx ctx{ &driver(), addr, buffer, len };
            Size done = 0u;
            const Status st = DmaArbiter::instance().run(
                makeJob(Driver::kRxRequest, config::DmaRequest::None, &ctx,
                        &ReadCtx::start, &ReadCtx::cancel),
                timeout_ms, done);
            bytes_read = done;
            return st;
        }
    }

/// Прочитать регистр через арбитр: занимает оба канала разом, чтобы не было взаимной блокировки.
    Status readRegisterQueued(Address addr, uint8_t reg, uint8_t& value,
                              uint32_t timeout_ms = 0u) noexcept {
        if (!addr.valid()) return Status::InvalidArg;
        if constexpr (!HasDmaRequests<Driver>::value) {
            return Status::NotSupported;
        } else {
            if (strategy() != Strategy::Dma) return Status::NotSupported;

            RegisterReadCtx ctx{ &driver(), addr, reg, value };
            Size done = 0u;
            return DmaArbiter::instance().run(
                makeJob(Driver::kTxRequest, Driver::kRxRequest, &ctx,
                        &RegisterReadCtx::start, &RegisterReadCtx::cancel),
                timeout_ms, done);
        }
    }

private:
    static inline Address current_address_{};

/// Опрос интерфейса вместо прерывания (Polling).
    static void poll_once(completion& /*c*/, void* /*arg*/) noexcept {
        driver().pollOnIrq();
    }

/// Снять незавершённую операцию: драйвер не должен держать указатель на объект завершения.
    static void release_if_pending(completion& token) noexcept {
        if (driver().pendingCompletion() == &token) (void)driver().abort();
    }

// Параметры работ арбитра: живут на стеке до завершения run().

    struct WriteCtx {
        Driver*     drv;
        Address     addr;
        const void* data;
        Size        len;

        static Status start(void* ctx, completion& token) noexcept {
            auto* c = static_cast<WriteCtx*>(ctx);
            (void)c->drv->setCompletion(token);
            return c->drv->startWrite(c->addr, c->data, c->len);
        }
        static void cancel(void* ctx) noexcept {
            (void)static_cast<WriteCtx*>(ctx)->drv->abort();
        }
    };

    struct RegisterWriteCtx {
        Driver* drv;
        Address addr;
        uint8_t buf[2];      ///< адрес регистра + значение

        RegisterWriteCtx(Driver* d, Address a, uint8_t reg, uint8_t value) noexcept
            : drv(d), addr(a), buf{ reg, value } {}

        static Status start(void* ctx, completion& token) noexcept {
            auto* c = static_cast<RegisterWriteCtx*>(ctx);
            (void)c->drv->setCompletion(token);
            return c->drv->startWrite(c->addr, c->buf, 2u);
        }
        static void cancel(void* ctx) noexcept {
            (void)static_cast<RegisterWriteCtx*>(ctx)->drv->abort();
        }
    };

    struct ReadCtx {
        Driver* drv;
        Address addr;
        void*   buf;
        Size    len;

        static Status start(void* ctx, completion& token) noexcept {
            auto* c = static_cast<ReadCtx*>(ctx);
            (void)c->drv->setCompletion(token);
            return c->drv->startRead(c->addr, c->buf, c->len);
        }
        static void cancel(void* ctx) noexcept {
            (void)static_cast<ReadCtx*>(ctx)->drv->abort();
        }
    };

    struct RegisterReadCtx {
        Driver* drv;
        Address addr;
        uint8_t reg;
        uint8_t& value;

        static Status start(void* ctx, completion& token) noexcept {
            auto* c = static_cast<RegisterReadCtx*>(ctx);
            (void)c->drv->setCompletion(token);
            return c->drv->startWriteRead(c->addr, &c->reg, 1u, &c->value, 1u);
        }
        static void cancel(void* ctx) noexcept {
            (void)static_cast<RegisterReadCtx*>(ctx)->drv->abort();
        }
    };

    static DmaJob makeJob(config::DmaRequest tx, config::DmaRequest rx, void* ctx,
                          DmaStartFn start, DmaCancelFn cancel) noexcept {
        DmaJob job{};
        job.tx     = tx;
        job.rx     = rx;
        job.owner  = &driver();
        job.start  = start;
        job.cancel = cancel;
        job.ctx    = ctx;
        return job;
    }

/// Владелец объекта завершения для операций с адресом.
    completion token_arena_{};
};

} // namespace embed::async
