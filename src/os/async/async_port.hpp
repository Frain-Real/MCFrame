#pragma once
// Асинхронный ввод-вывод с линейным API: задача спит, передачу ведёт DMA/прерывания.
// Стратегия (Polling/Async/Dma) выбирается интерфейсом; Hal передаётся trait-структурой.

#include "async_completion.hpp"
#include "async_strategy.hpp"   // async::Strategy, DriverStrategy

namespace embed::async {

/// Необязательные операции HAL по умолчанию (poll/maxChunk).
template <typename Hal, typename = void>
struct HalDefaultPoll {
    static void poll(async::completion& /*c*/, void* /*arg*/) noexcept {}
};

template <typename Hal>
struct HalDefaultPoll<Hal, std::void_t<decltype(Hal::poll_on_irq())>> {
    static void poll(async::completion& c, void* arg) noexcept {
        Hal::poll_on_irq();
        (void)c;
        (void)arg;
    }
};

template <typename Hal, typename = void>
struct HalDefaultChunk {
    static constexpr Size value = 0u;      // 0 = без ограничения
};

template <typename Hal>
struct HalDefaultChunk<Hal, std::void_t<decltype(Hal::max_chunk())>> {
    static constexpr Size value = Hal::max_chunk();
};

template <typename Hal, typename = void>
struct HalDefaultCancel {
    static void cancel() noexcept {}
};

template <typename Hal>
struct HalDefaultCancel<Hal, std::void_t<decltype(Hal::cancel_transfer())>> {
    static void cancel() noexcept { Hal::cancel_transfer(); }
};

/// Порт последовательного ввода-вывода. Hal задаёт strategy(), startWrite/startRead и poll.
/// Объект завершения принадлежит порту (completion_), а не стеку вызова: драйвер
/// сохраняет указатель и завершает операцию позже.
template <typename Hal, uint32_t DefaultTimeoutMs = 1000u>
class AsyncPort {
public:
    using Completion = async::completion;

    AsyncPort() noexcept  = default;

    AsyncPort(const AsyncPort&)            = delete;
    AsyncPort& operator=(const AsyncPort&) = delete;


/// Таймаут операций по умолчанию, мс; 0 — без ограничения.
    void setDefaultTimeout(uint32_t ms) noexcept { default_timeout_ms_ = ms; }
    uint32_t defaultTimeout() const noexcept { return default_timeout_ms_; }

/// Дополнительно вызывать пользовательский колбэк (нужен вне задачи, например в ISR).
    void setCompletionCallback(DoneCallback cb, void* arg) noexcept {
        user_cb_     = cb;
        user_cb_arg_ = arg;
    }

    Strategy strategy() const noexcept { return Hal::strategy(); }


/// Отправить буфер целиком; внутри задача спит до завершения передачи.
    Status write(const void* data, Size len) noexcept {
        return write(data, len, default_timeout_ms_);
    }

    Status write(const void* data, Size len, uint32_t timeout_ms) noexcept {
        if (data == nullptr || len == 0u) return Status::InvalidArg;

        const auto* bytes = static_cast<const uint8_t*>(data);
        Size sent = 0u;

        while (sent < len) {
            Size chunk = len - sent;
            constexpr Size kLimit = HalDefaultChunk<Hal>::value;
            if (kLimit != 0u && chunk > kLimit) chunk = kLimit;

            const Status st = transfer(chunk, timeout_ms,
                                       [&](Completion& c) {
                                           return Hal::startWrite(c, bytes + sent, chunk);
                                       });
            if (st != Status::Ok) return st;

// Hal обязан вернуть реально переданное число байт (иначе частичная запись зациклится).
            Size done = last_completion_.transferred();
            if (done == 0u) done = chunk;      // драйвер не сообщает — считаем всё
            if (done > chunk) done = chunk;
            sent += done;
        }
        return Status::Ok;
    }

/// Отправить строку (без завершающего нуля).
    Status write(const char* text) noexcept {
        if (text == nullptr) return Status::InvalidArg;
        Size n = 0u;
        while (text[n] != '\0') ++n;
        return write(text, n);
    }

/// Отправить строку с CRLF.
    Status writeLine(const char* text) noexcept {
        const Status st = write(text);
        if (st != Status::Ok) return st;
        return write("\r\n", 2u);
    }

/// Прочитать хотя бы один байт; bytes_read == 0 при Ok — данных нет.
    Status read(void* buf, Size capacity, Size& bytes_read) noexcept {
        return read(buf, capacity, bytes_read, default_timeout_ms_);
    }

    Status read(void* buf, Size capacity, Size& bytes_read,
                uint32_t timeout_ms) noexcept {
        bytes_read = 0u;
        if (buf == nullptr || capacity == 0u) return Status::InvalidArg;

        const Status st = transfer(capacity, timeout_ms,
                                   [&](Completion& c) {
                                       return Hal::startRead(c, buf, capacity);
                                   });
        if (st != Status::Ok) return st;

        Size got = last_completion_.transferred();
        if (got > capacity) got = capacity;
        bytes_read = got;
        return Status::Ok;
    }

/// Прочитать ровно capacity байт или вернуть Timeout.
    Status readExact(void* buf, Size capacity, uint32_t timeout_ms) noexcept {
        if (buf == nullptr || capacity == 0u) return Status::InvalidArg;

        auto* out = static_cast<uint8_t*>(buf);
        Size got = 0u;

        const uint64_t start = kernel::has_time() ? kernel::time_ms() : 0u;

        while (got < capacity) {
            Size chunk = 0u;
            uint32_t left = timeout_ms;
            if (timeout_ms != 0u && kernel::has_time()) {
                const uint32_t spent = static_cast<uint32_t>(kernel::time_ms() - start);
                if (spent >= timeout_ms) return Status::Timeout;
                left = timeout_ms - spent;
            }

            const Status st = read(out + got, capacity - got, chunk, left);
            if (st == Status::Timeout) return Status::Timeout;
            if (st != Status::Ok) return st;

            got += chunk;
            if (chunk == 0u) {
// Неблокирующий HAL: уступаем и пробуем снова.
                kernel::yield();
            }
        }
        return Status::Ok;
    }

/// Читать до терминатора или заполнения буфера; терминатор поглощается и не входит в длину.
    Status readUntil(void* buf, Size capacity, Size& bytes_read,
                     char terminator, uint32_t timeout_ms) noexcept {
        bytes_read = 0u;
        if (buf == nullptr || capacity == 0u) return Status::InvalidArg;

        auto* out = static_cast<uint8_t*>(buf);
        const uint64_t start = kernel::has_time() ? kernel::time_ms() : 0u;

        for (;;) {
            if (bytes_read >= capacity) return Status::NoMemory;

            uint32_t left = timeout_ms;
            if (timeout_ms != 0u && kernel::has_time()) {
                const uint32_t spent = static_cast<uint32_t>(kernel::time_ms() - start);
                if (spent >= timeout_ms) return Status::Timeout;
                left = timeout_ms - spent;
            }

            Size got = 0u;
            const Status st = read(out + bytes_read, capacity - bytes_read, got, left);
            if (st == Status::Timeout) return Status::Timeout;
            if (st != Status::Ok) return st;

            for (Size i = 0; i < got; ++i) {
                if (static_cast<char>(out[bytes_read]) == terminator) {
                    return Status::Ok;      // терминатор не включаем
                }
                ++bytes_read;
            }

            if (got == 0u) kernel::yield();
        }
    }

/// Прервать текущую передачу.
    Status cancel() noexcept {
        HalDefaultCancel<Hal>::cancel();
        return Status::Ok;
    }

/// Последний результат завершения.
    const Completion& lastCompletion() const noexcept { return last_completion_; }


/// Вызывать из обработчика приёма: завершает операцию и будит задачу.
    bool onRxComplete(Size bytes) noexcept {
        return last_completion_.post_ok(bytes);
    }

/// Вызывать из обработчика передачи.
    bool onTxComplete(Size bytes) noexcept {
        return last_completion_.post_ok(bytes);
    }

/// Вызывать из обработчика DMA (HT или TC).
    bool onDmaComplete(Size bytes) noexcept {
        return last_completion_.post_ok(bytes);
    }

/// Вызывать из обработчика ошибки интерфейса.
    bool onError(Status st) noexcept {
        return last_completion_.post_error(st);
    }

/// Объект завершения текущей операции (его завершает Hal).
    Completion& pending() noexcept { return last_completion_; }

private:
/// Каркас операции: подготовка -> старт -> ожидание.
    template <typename StartFn>
    Status transfer(Size /*len*/, uint32_t timeout_ms, StartFn start) noexcept {
        const WaitPolicy policy = (timeout_ms == 0u)
                                ? WaitPolicy::Forever
                                : WaitPolicy::Timeout;

        last_completion_.reset(policy, timeout_ms, user_cb_, user_cb_arg_);

// Для Polling ожидание обязано опрашивать интерфейс, иначе драйвер не завершит операцию.
        if (Hal::strategy() == Strategy::Polling) {
            last_completion_.set_poll(&HalDefaultPoll<Hal>::poll, nullptr);
        }

        last_completion_.begin();

        const Status st = start(last_completion_);
        if (st != Status::Ok) {
// Передача не началась — снимаем защёлку, чтобы объект не остался завершённым.
            (void)last_completion_.post_error(st);
            return st;
        }

// Задача уходит в сон.
        if (!last_completion_.wait()) return Status::Unavailable;

        return last_completion_.status();
    }

/// Владелец объекта завершения.
    Completion    last_completion_{};
    uint32_t      default_timeout_ms_ = DefaultTimeoutMs;
    DoneCallback  user_cb_            = nullptr;
    void*         user_cb_arg_        = nullptr;
};

} // namespace embed::async
