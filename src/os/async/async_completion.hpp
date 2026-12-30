#pragma once
// Объект завершения асинхронной операции: задача спит, её будит ISR/DMA или таймаут.
// Одноразовый: перед новой операцией begin()/reset, результат несёт статус и объём.

#include "async_kernel.hpp"
#include "../core/primitives/types.hpp"   // atomic_t / atomic_bool / MemoryOrder

namespace embed::async {

/// Ограничение времени ожидания.
enum class WaitPolicy : uint8_t {
/// Ждать до завершения.
    Forever = 0,
/// Ждать не дольше timeout_ms.
    Timeout,
};

/// Результат завершения операции.
struct Completion {
    Status status      = Status::Busy;
    Size   transferred = 0u;
};

/// Колбэк завершения: вызывается из ISR/DMA или цикла ожидания — без блокировок и сна.
using DoneCallback = void (*)(const Completion& result, void* arg) noexcept;

class completion;   // объявлен ниже

/// Опрос интерфейса, вызывается в цикле ожидания (стратегия Polling).
using PollCallback = void (*)(completion& self, void* arg) noexcept;

namespace detail {
/// Бюджет уступок, если время недоступно (таймер не запущен).
inline constexpr uint32_t kNoTimerYieldBudget = 10000u;
} // namespace detail

/// Одноразовый объект завершения операции ввода-вывода.
class completion {
public:
    completion() noexcept = default;

    completion(const completion&)            = delete;
    completion& operator=(const completion&) = delete;


/// Подготовить к новой операции.
    void reset(WaitPolicy policy = WaitPolicy::Forever,
               uint32_t   timeout_ms = 0u,
               DoneCallback cb = nullptr,
               void*      cb_arg = nullptr) noexcept {
        status_      = Status::Busy;
        transferred_ = 0u;
        cb_          = cb;
        cb_arg_      = cb_arg;
        policy_      = policy;
        timeout_ms_  = timeout_ms;
        start_ms_    = 0u;
        spin_budget_ = detail::kNoTimerYieldBudget;
// Снятие защёлки Relaxed: порядок задаёт следующий store(done_, Release).
        waiting_.store(nullptr, MemoryOrderRelaxed);

// Защёлку снимаем последней: ISR увидит согласованное состояние.
        done_.store(false, MemoryOrderRelease);
    }

/// Начать отсчёт таймаута (перед стартом передачи).
    void begin() noexcept {
        if (policy_ == WaitPolicy::Timeout && kernel::has_time()) {
            start_ms_ = kernel::time_ms();
        }
    }


/// Завершить операцию; безопасно из прерывания. false — уже было завершено.
    bool post(const Completion& result) noexcept {
        bool expected = false;
// CAS false -> true: первый вызов выигрывает защёлку; strong, т.к. цикла нет.
        if (!done_.compare_exchange_strong(expected, true,
                                          MemoryOrderAcqRel,
                                          MemoryOrderAcquire)) {
            return false;
        }

        status_      = result.status;
        transferred_ = result.transferred;

        if (cb_ != nullptr) {
            const Completion snapshot = result;
            cb_(snapshot, cb_arg_);
        }

// Обмен атомарный: либо задача увидит done_ и не уснёт, либо уже ждёт и получит wake.
        TaskHandler w = waiting_.exchange(nullptr, MemoryOrderAcqRel);
        if (w != nullptr) (void)kernel::wake(w);

        return true;
    }

    bool post_ok(Size transferred = 0u) noexcept {
        return post(Completion{Status::Ok, transferred});
    }

    bool post_error(Status st) noexcept {
        return post(Completion{st, 0u});
    }


    bool done() const noexcept {
        return done_.load(MemoryOrderAcquire);
    }

/// Дождаться завершения; false — ждать невозможно (нет контекста задачи).
    bool wait() noexcept {
        if (done()) return true;

// Удержание от глубокого сна: в STOP периферия остановится и обмен не завершится.
        kernel::KeepAwake keep_awake;

        if (kernel::in_task()) {
            return kernel::has_time() ? wait_with_timer() : wait_with_budget();
        }

// Планировщик не запущен: ограниченный цикл опроса.
        return wait_without_task();
    }

/// Опрос без ожидания.
    bool poll() noexcept {
        if (done()) return true;

        if (policy_ == WaitPolicy::Timeout && kernel::has_time()) {
            if (elapsed_ms() >= timeout_ms_) {
                (void)post(Completion{Status::Timeout, transferred_});
            }
        }
        return done();
    }


/// Копия результата (по значению).
    Completion result() const noexcept {
        return Completion{status_, transferred_};
    }

    Status status()      const noexcept { return status_; }
    Size   transferred() const noexcept { return transferred_; }

/// Сколько миллисекунд прошло с begin().
    uint32_t elapsed_ms() const noexcept {
        if (!kernel::has_time()) return 0u;
        return static_cast<uint32_t>(kernel::time_ms() - start_ms_);
    }

    void set_callback(DoneCallback cb, void* arg) noexcept {
        cb_     = cb;
        cb_arg_ = arg;
    }

/// Задать опрос интерфейса для Polling.
    void set_poll(PollCallback poll_fn, void* arg) noexcept {
        poll_     = poll_fn;
        poll_arg_ = arg;
    }

    bool has_waiter() const noexcept {
        return waiting_.load(MemoryOrderAcquire) != nullptr;
    }

private:
/// Остаток таймаута в тиках с округлением вверх.
    uint32_t ticks_left() const noexcept {
        constexpr uint32_t kYieldCostMs = 1u;
        const uint64_t now = kernel::time_ms();
        const uint32_t elapsed = static_cast<uint32_t>(now - start_ms_);
        if (elapsed >= timeout_ms_) return 0u;
        return (timeout_ms_ - elapsed + kYieldCostMs - 1u) / kYieldCostMs;
    }

    bool wait_with_timer() noexcept {
        for (;;) {
            if (done()) return true;

            const TaskHandler self = kernel::current();
            if (self == nullptr) return done();

            do_poll();                              // Polling-стратегия

            if (policy_ == WaitPolicy::Timeout) {
                const uint32_t ticks = ticks_left();
                if (ticks == 0u) break;             // время вышло
                park(self);
                if (done()) return true;            // успело завершиться
                (void)kernel::block_on(this, ticks);
            } else {
                park(self);
                if (done()) return true;
                (void)kernel::block_on(this, 0u);   // без ограничения
            }
        }

        (void)post(Completion{Status::Timeout, transferred_});
        return true;
    }

/// Ожидание без контекста задачи: опрос + уступка.
    bool wait_without_task() noexcept {
        for (;;) {
            if (done()) return true;
            if (spin_budget_ == 0u) {
                (void)post(Completion{Status::Timeout, transferred_});
                return true;
            }
            --spin_budget_;
            do_poll();
            if (done()) return true;
            kernel::yield();
        }
    }

    bool wait_with_budget() noexcept {
        for (;;) {
            if (done()) return true;
            if (spin_budget_ == 0u) {
                (void)post(Completion{Status::Timeout, transferred_});
                return true;
            }
            --spin_budget_;
            do_poll();                              // Polling-стратегия
            if (done()) return true;
            kernel::yield();                        // уступаем, не крутимся
        }
    }

    void do_poll() noexcept {
        if (poll_ != nullptr) poll_(*this, poll_arg_);
    }

/// Припарковать себя как ожидающего; атомарность обязательна.
    void park(TaskHandler self) noexcept {
        TaskHandler expected = nullptr;
        (void)waiting_.compare_exchange_strong(expected, self,
                                              MemoryOrderAcqRel,
                                              MemoryOrderAcquire);
    }

/// Защёлка «операция завершена»: atomic, а не volatile.
    atomic_bool done_{false};

    Status        status_      = Status::Busy;
    Size          transferred_ = 0u;

    DoneCallback  cb_          = nullptr;
    void*         cb_arg_      = nullptr;
    PollCallback  poll_        = nullptr;
    void*         poll_arg_    = nullptr;

    WaitPolicy    policy_      = WaitPolicy::Forever;
    uint32_t      timeout_ms_  = 0u;
    uint64_t      start_ms_    = 0u;
    uint32_t      spin_budget_ = detail::kNoTimerYieldBudget;

/// Задача, ожидающая завершения (nullptr — никто).
    atomic_t<TaskHandler> waiting_{nullptr};
};

} // namespace embed::async
