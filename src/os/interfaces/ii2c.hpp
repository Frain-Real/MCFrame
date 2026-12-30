#pragma once

#include "iinterface.hpp"
#include "../async/async_completion.hpp"
#include "../async/async_strategy.hpp"

namespace embed {

/// 7-битный адрес I2C.
struct I2cAddress {
    uint8_t value = 0u;

    explicit constexpr I2cAddress(uint8_t a = 0u) noexcept : value(a & 0x7Fu) {}

    constexpr uint8_t writeByte() const noexcept {
        return static_cast<uint8_t>(value << 1);
    }
    constexpr uint8_t readByte() const noexcept {
        return static_cast<uint8_t>((value << 1) | 1u);
    }
    constexpr bool valid() const noexcept {
        return value != 0u && value < 0x78u;
    }
};

/// Интерфейс I2C; адрес передаётся в каждой операции, завершение — по стратегии.
template<typename Impl>
class II2c : public IHwInterface<Impl>
{
public:
    enum class Speed { Standard100k, Fast400k, FastPlus1M };
    enum class MasterMode { Master, Slave };

    using Address = I2cAddress;

    struct Config
    {
        Speed      speed = Speed::Standard100k;
        bool       enableClockStretching = true;
        MasterMode role = MasterMode::Master;
/// Частота APB1, Гц (у STM32F103 — 36 МГц); нужна для таймингов.
        uint32_t   peripheralClockHz = 36000000u;
        Address    ownAddress{};
    };

    using AsyncMode = typename IHwInterface<Impl>::AsyncMode;


    Status configure(const Config& config) noexcept {
        return self().configure(config);
    }


    Status setCompletion(async::completion& token) noexcept {
        return self().setCompletion(token);
    }

    Status startWrite(Address addr, const void* data, Size len) noexcept {
        return self().startWrite(addr, data, len);
    }

    Status startRead(Address addr, void* buffer, Size len) noexcept {
        return self().startRead(addr, buffer, len);
    }

    Status startWriteRead(Address addr, const void* tx, Size tx_len,
                          void* rx, Size rx_len) noexcept {
        return self().startWriteRead(addr, tx, tx_len, rx, rx_len);
    }

    Status abort() noexcept { return self().abort(); }

    static constexpr bool hasDma() noexcept { return Impl::kHasDma; }


/// Подключить опрос интерфейса к ожиданию (нужно для Polling).
    static void armPoll(async::completion& token) noexcept {
        if (async::DriverStrategy<Impl>::get() == async::Strategy::Polling) {
            token.set_poll(&poll_once, nullptr);
        }
    }

/// Снять незавершённую операцию, чтобы драйвер не держал указатель на локальный объект.
    void releaseIfPending(async::completion& token) noexcept {
        if (self().pendingCompletion() == &token) (void)self().abort();
    }

    static Status waitCompletion(async::completion& token,
                                 Timeout timeout) noexcept {
        if (timeout != WaitForever) {
            token.reset(async::WaitPolicy::Timeout, static_cast<uint32_t>(timeout));
        }
        token.begin();
        (void)token.wait();
        return token.status();
    }

    Status write(Address addr, const void* data, Size len, Size& written,
                 Timeout timeout = WaitForever) noexcept {
        written = 0u;
        if (data == nullptr || len == 0u || !addr.valid()) return Status::InvalidArg;

        async::completion token;
        token.reset(timeout == WaitForever ? async::WaitPolicy::Forever
                                           : async::WaitPolicy::Timeout,
                    static_cast<uint32_t>(timeout));
        armPoll(token);

        const Status st = setCompletion(token);
        if (st != Status::Ok) return st;

        token.begin();
        const Status start = startWrite(addr, data, len);
        if (start != Status::Ok) { (void)token.post_error(start); return start; }

        (void)token.wait();
        written = token.transferred();
        releaseIfPending(token);
        return token.status();
    }

    Status read(Address addr, void* buffer, Size len, Size& bytesRead,
                Timeout timeout = WaitForever) noexcept {
        bytesRead = 0u;
        if (buffer == nullptr || len == 0u || !addr.valid()) return Status::InvalidArg;

        async::completion token;
        token.reset(timeout == WaitForever ? async::WaitPolicy::Forever
                                           : async::WaitPolicy::Timeout,
                    static_cast<uint32_t>(timeout));
        armPoll(token);

        const Status st = setCompletion(token);
        if (st != Status::Ok) return st;

        token.begin();
        const Status start = startRead(addr, buffer, len);
        if (start != Status::Ok) { (void)token.post_error(start); return start; }

        (void)token.wait();
        bytesRead = token.transferred();
        releaseIfPending(token);
        return token.status();
    }

/// Запись + повторный START + чтение (STOP между фазами не ставится).
    Status writeRead(Address addr,
                     const void* tx, Size tx_len,
                     void* rx, Size rx_len, Size& bytesRead,
                     Timeout timeout = WaitForever) noexcept {
        bytesRead = 0u;
        if (tx == nullptr || tx_len == 0u || rx == nullptr || rx_len == 0u) {
            return Status::InvalidArg;
        }
        if (!addr.valid()) return Status::InvalidArg;

        async::completion token;
        token.reset(timeout == WaitForever ? async::WaitPolicy::Forever
                                           : async::WaitPolicy::Timeout,
                    static_cast<uint32_t>(timeout));
        armPoll(token);

        const Status st = setCompletion(token);
        if (st != Status::Ok) return st;

        token.begin();
        const Status start = startWriteRead(addr, tx, tx_len, rx, rx_len);
        if (start != Status::Ok) { (void)token.post_error(start); return start; }

        (void)token.wait();
        bytesRead = token.transferred();
        releaseIfPending(token);
        return token.status();
    }

    Status readRegister(Address addr, uint8_t reg, uint8_t& value,
                        Timeout timeout = WaitForever) noexcept {
        Size got = 0u;
        const Status st = writeRead(addr, &reg, 1u, &value, 1u, got, timeout);
        if (st != Status::Ok) return st;
        return (got == 1u) ? Status::Ok : Status::Timeout;
    }

    Status writeRegister(Address addr, uint8_t reg, uint8_t value,
                         Timeout timeout = WaitForever) noexcept {
        const uint8_t buf[2] = { reg, value };
        Size written = 0u;
        return write(addr, buf, 2u, written, timeout);
    }

/// Сканирование шины: found[i] — устройство ответило; до 127 операций.
    Status scan(bool (&found)[128], Timeout per_addr_timeout = 5u) noexcept {
        for (unsigned i = 0u; i < 128u; ++i) found[i] = false;

        for (uint8_t a = 1u; a < 0x78u; ++a) {
            const Address addr{a};
            const Status st = self().probe(addr, per_addr_timeout);
            if (st == Status::Ok)                  found[a] = true;
            else if (st == Status::HardwareError)  return st;   // шина сломана
        }
        return Status::Ok;
    }

    Status recover() noexcept {
        return self().recover();
    }

    void onCompleteIrq() noexcept { self().onCompleteIrq(); }
    void onErrorIrq(Status st) noexcept { self().onErrorIrq(st); }
    void pollOnIrq() noexcept { self().pollOnIrq(); }

    async::completion* pendingCompletion() noexcept {
        return self().pendingCompletion();
    }

protected:
    II2c() = default;

private:
    Impl&       self()       noexcept { return *static_cast<Impl*>(this); }
    const Impl& self() const noexcept { return *static_cast<const Impl*>(this); }

    static void poll_once(async::completion& /*c*/, void* /*arg*/) noexcept {
        Impl::instance().pollOnIrq();
    }
};

}
