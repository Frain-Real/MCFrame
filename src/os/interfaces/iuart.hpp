#pragma once
#include "iinterface.hpp"
#include "../async/async_completion.hpp"
#include "../async/async_strategy.hpp"   // async::Strategy, DriverStrategy

namespace embed {

/// Интерфейс UART: наследник даёт примитивы и хуки прерываний; приложение использует
/// линейный API (AsyncPort или блокирующие методы ниже). Завершение — по стратегии.
template<typename Impl>
class IUart : public IHwInterface<Impl>
{
public:
    enum class Parity { None, Odd, Even };

    enum class StopBits { One, OneAndHalf, Two };

    struct Config
    {
        unsigned baudRate = 115200u;
        unsigned dataBits = 8u;
        Parity   parity   = Parity::None;
        StopBits stopBits = StopBits::One;
/// Включить аппаратный поток (RTS/CTS), если есть.
        bool     flowControl = false;
    };

    using AsyncMode = typename IHwInterface<Impl>::AsyncMode;


    Status configure(const Config& config) noexcept {
        return self().configure(config);
    }

// Асинхронный запуск для AsyncPort: setCompletion(&token), startWrite/startRead,
// завершение из ISR/DMA через token->post_ok()/post_error(); порт ждёт и просыпается.

/// Отправить строку с CRLF.
    Status setCompletion(async::completion& token) noexcept {
        return self().setCompletion(token);
    }

/// Запустить передачу и вернуться сразу; завершение — через привязанный объект.
    Status startWrite(const void* data, Size len) noexcept {
        return self().startWrite(data, len);
    }

/// Запустить приём и вернуться сразу.
    Status startRead(void* buffer, Size capacity) noexcept {
        return self().startRead(buffer, capacity);
    }

/// Привязать объект завершения к текущей операции.
    Status abort() noexcept { return self().abort(); }

/// Включить/выключить приём.
    static constexpr bool hasDma() noexcept { return Impl::kHasDma; }

// Линейные методы ждут completion напрямую, поэтому в Polling вооружают его
// опросом (armPoll): иначе драйвер опроса не завершит операцию.

// Приём/передача в прерывании не должны перетирать друг друга.
    static void armPoll(async::completion& token) noexcept {
        if (async::DriverStrategy<Impl>::get() == async::Strategy::Polling) {
            token.set_poll(&poll_once, nullptr);
        }
    }

/// Снять операцию, если не завершилась: драйвер не должен держать указатель на локальный объект.
    void releaseIfPending(async::completion& token) noexcept {
        if (self().pendingCompletion() == &token) (void)self().abort();
    }

/// Проверить достижимость скорости (без обязательства её применить).
    Status write(const void* data, Size len, Size& written,
                 Timeout timeout = WaitForever) noexcept {
        written = 0u;
        if (data == nullptr || len == 0u) return Status::InvalidArg;

        async::completion token;
        token.reset(timeout == WaitForever ? async::WaitPolicy::Forever
                                           : async::WaitPolicy::Timeout,
                    static_cast<uint32_t>(timeout));
        armPoll(token);

        const Status st = setCompletion(token);
        if (st != Status::Ok) return st;

        token.begin();
        const Status start = startWrite(data, len);
        if (start != Status::Ok) {
            (void)token.post_error(start);
            return start;
        }
        (void)token.wait();
        written = token.transferred();
        releaseIfPending(token);
        return token.status();
    }

/// Прочитать данные.
    Status read(void* buffer, Size capacity, Size& bytesRead,
                Timeout timeout = WaitForever) noexcept {
        bytesRead = 0u;
        if (buffer == nullptr || capacity == 0u) return Status::InvalidArg;

        async::completion token;
        token.reset(timeout == WaitForever ? async::WaitPolicy::Forever
                                           : async::WaitPolicy::Timeout,
                    static_cast<uint32_t>(timeout));
        armPoll(token);

        const Status st = setCompletion(token);
        if (st != Status::Ok) return st;

        token.begin();
        const Status start = startRead(buffer, capacity);
        if (start != Status::Ok) {
            (void)token.post_error(start);
            return start;
        }
        (void)token.wait();
        bytesRead = token.transferred();
        releaseIfPending(token);
        return token.status();
    }

/// Отправить буфер (в режиме вызова приём отправленных байт игнорируется).
    Status writeLine(const char* text) noexcept {
        if (text == nullptr) return Status::InvalidArg;
        Size n = 0u;
        while (text[n] != '\0') ++n;

        Size written = 0u;
        Status st = write(text, n, written);
        if (st != Status::Ok) return st;
        st = write("\r\n", 2u, written);
        return st;
    }

/// Отправить строку (без завершающего нуля).
    Status readLine(void* buffer, Size capacity, Size& bytesRead,
                    uint32_t timeout = 1000u) noexcept {
        if (buffer == nullptr || capacity == 0u) return Status::InvalidArg;

        auto* out = static_cast<uint8_t*>(buffer);
        bytesRead = 0u;

        const uint64_t start = IHwInterface<Impl>::timerNow();
        for (;;) {
            if (bytesRead >= capacity) return Status::NoMemory;

            uint32_t left = timeout;
            if (timeout != 0u && IHwInterface<Impl>::timerAvailable()) {
                const uint32_t spent =
                    static_cast<uint32_t>(IHwInterface<Impl>::timerNow() - start);
                if (spent >= timeout) return Status::Timeout;
                left = timeout - spent;
            }

            Size got = 0u;
            const Status st = read(out + bytesRead, capacity - bytesRead, got, left);
            if (st == Status::Timeout) return Status::Timeout;
            if (st != Status::Ok) return st;

            for (Size i = 0u; i < got; ++i) {
                if (static_cast<char>(out[bytesRead]) == '\n') {
// Отбрасываем CR перед LF.
                    if (bytesRead > 0u && static_cast<char>(out[bytesRead - 1u]) == '\r') {
                        --bytesRead;
                    }
                    return Status::Ok;
                }
                ++bytesRead;
            }

            if (got == 0u) IHwInterface<Impl>::yieldCpu();
        }
    }

// Точки входа для драйвера (из его обработчиков); приложение их не трогает.

/// Вызывается из обработчика приёма.
    void onRxIrq() noexcept { self().onRxIrq(); }
/// Вызывается из обработчика передачи.
    void onTxIrq() noexcept { self().onTxIrq(); }
/// Вызывается из обработчика DMA (HT или TC).
    void onErrorIrq(Status st) noexcept { self().onErrorIrq(st); }

/// Вызывается при ошибке линии/переполнении/четности.
    async::completion* pendingCompletion() noexcept {
        return self().pendingCompletion();
    }

/// Обслуживание без прерываний: опрос регистров.
    void pollOnIrq() noexcept { self().pollOnIrq(); }

protected:
    IUart() = default;

private:
    Impl&       self()       noexcept { return *static_cast<Impl*>(this); }
    const Impl& self() const noexcept { return *static_cast<const Impl*>(this); }

    /// Опрос интерфейса вместо прерывания — для стратегии Polling.
    static void poll_once(async::completion& /*c*/, void* /*arg*/) noexcept {
        Impl::instance().pollOnIrq();
    }
};

}
