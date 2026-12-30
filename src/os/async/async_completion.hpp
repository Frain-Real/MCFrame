#pragma once
// Одноразовый объект завершения: задача спит, её будит ISR/DMA или таймаут.

#include "async_kernel.hpp"
#include "../core/primitives/types.hpp"

namespace embed::async {

enum class WaitPolicy : uint8_t {
    Forever = 0,
    Timeout,
};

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

class completion {
public:
    completion() noexcept = default;

    completion(const completion&)            = delete;
    completion& operator=(const completion&) = delete;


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
        claim_on_timeout_ = true;
        // Relaxed: порядок задаёт следующий store(done_, Release).
        waiting_.store(nullptr, MemoryOrderRelaxed);

        // Защёлку снимаем последней: ISR увидит согласованное состояние.
        done_.store(false, MemoryOrderRelease);
        claimed_.store(false, MemoryOrderRelease);
    }

    void begin() noexcept {
        if (policy_ == WaitPolicy::Timeout && kernel::has_time()) {
            start_ms_ = kernel::time_ms();
        }
    }


    /// Безопасно из прерывания; false — уже было завершено.
    bool post(const Completion& result) noexcept {
        bool expected = false;
        // Отдельная заявка на завершение: done_ публикуем только ПОСЛЕ записи
        // результата, иначе другое ядро увидит done()==true со старыми
        // status_/transferred_ (гонка порядка записи).
        if (!claimed_.compare_exchange_strong(expected, true,
                                          MemoryOrderAcqRel,
                                          MemoryOrderAcquire)) {
            return false;
        }

        status_      = result.status;
        transferred_ = result.transferred;
        done_.store(true, MemoryOrderRelease);

        if (cb_ != nullptr) {
            const Completion snapshot = result;
            cb_(snapshot, cb_arg_);
        }

        // Либо задача увидит done_ и не уснёт, либо уже ждёт и получит wake.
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

    /// Статус ожидания: результат операции (Ok/ошибка устройства), Timeout
    /// при локальном истечении таймаута или Unavailable без контекста задачи.
    Status wait_status() noexcept {
        if (done()) return status_;

        // В STOP периферия остановится и обмен не завершится.
        kernel::KeepAwake keep_awake;

        if (kernel::in_task()) {
            return kernel::has_time() ? wait_with_timer() : wait_with_budget();
        }

        // Планировщик не запущен: ограниченный цикл опроса.
        return wait_without_task();
    }

    /// true — операция завершилась (успешно или ошибкой устройства).
    /// false — локальный таймаут или ожидание невозможно; статус — в status().
    bool wait() noexcept {
        const Status st = wait_status();
        return st != Status::Timeout && st != Status::Unavailable;
    }

    bool poll() noexcept {
        if (done()) return true;

        if (policy_ == WaitPolicy::Timeout && kernel::has_time()) {
            if (elapsed_ms() >= timeout_ms_) {
                (void)post(Completion{Status::Timeout, transferred_});
            }
        }
        return done();
    }

    /// Ожидать завершения не дольше timeout_ms, НЕ завершая операцию по
    /// таймауту: токен остаётся активным, поздний post() будет принят.
    /// true — операция завершилась (out — её статус), false — истёк срок.
    bool wait_for(uint32_t timeout_ms, Status& out) noexcept {
        if (done()) { out = status_; return true; }

        const WaitPolicy saved_policy  = policy_;
        const uint32_t   saved_timeout = timeout_ms_;
        const uint64_t   saved_start   = start_ms_;
        const bool       saved_claim   = claim_on_timeout_;

        policy_           = WaitPolicy::Timeout;
        timeout_ms_       = timeout_ms;
        claim_on_timeout_ = false;
        if (kernel::has_time()) start_ms_ = kernel::time_ms();

        (void)wait_status();

        policy_           = saved_policy;
        timeout_ms_       = saved_timeout;
        start_ms_         = saved_start;
        claim_on_timeout_ = saved_claim;

        out = done() ? status_ : Status::Timeout;
        return done();
    }


    Completion result() const noexcept {
        return Completion{status_, transferred_};
    }

    Status status()      const noexcept { return status_; }
    Size   transferred() const noexcept { return transferred_; }

    uint32_t elapsed_ms() const noexcept {
        if (!kernel::has_time()) return 0u;
        return static_cast<uint32_t>(kernel::time_ms() - start_ms_);
    }

    void set_callback(DoneCallback cb, void* arg) noexcept {
        cb_     = cb;
        cb_arg_ = arg;
    }

    void set_poll(PollCallback poll_fn, void* arg) noexcept {
        poll_     = poll_fn;
        poll_arg_ = arg;
    }

    bool has_waiter() const noexcept {
        return waiting_.load(MemoryOrderAcquire) != nullptr;
    }

private:
    uint32_t ticks_left() const noexcept {
        // block_on() ждёт ТИКИ планировщика, а не миллисекунды: период тика
        // задаёт OsTimer::TickMs() (по умолчанию 10 мс). Остаток округляем
        // вверх, чтобы не проснуться раньше срока и не спать в 10 раз дольше.
        const uint32_t tick_ms = config::OsTimer::TickMs();
        const uint32_t div = (tick_ms == 0u) ? 1u : tick_ms;
        const uint64_t now = kernel::time_ms();
        const uint32_t elapsed = static_cast<uint32_t>(now - start_ms_);
        if (elapsed >= timeout_ms_) return 0u;
        const uint64_t remaining = timeout_ms_ - elapsed;
        return static_cast<uint32_t>((remaining + div - 1u) / div);
    }

    Status wait_with_timer() noexcept {
        bool parked = false;
        for (;;) {
            if (done()) return finish_success(parked);

            const TaskHandler self = kernel::current();
            if (self == nullptr) return done() ? status_ : Status::Unavailable;

            do_poll();
            if (done()) return finish_success(parked);

            if (policy_ == WaitPolicy::Timeout) {
                const uint32_t ticks = ticks_left();
                if (ticks == 0u) return local_timeout(parked);
                park(self);
                parked = true;
                if (done()) return finish_success(parked);
                const Status st = kernel::block_on(this, ticks);
                if (done()) return finish_success(parked);
                if (st == Status::Timeout) return local_timeout(parked);
            } else {
                park(self);
                parked = true;
                if (done()) return finish_success(parked);
                (void)kernel::block_on(this, 0u);
            }
        }
    }

    /// Завершение пришло извне: снимаем регистрацию ожидающего. Если post()
    /// уже успел забрать waiting_ (наши exchange вернул nullptr), он мог
    /// разбудить нас, пока мы ещё running; гасим такой отложенный wake.
    Status finish_success(bool parked) noexcept {
        const TaskHandler prev = waiting_.exchange(nullptr, MemoryOrderAcqRel);
        if (parked && prev == nullptr) {
            const TaskHandler self = kernel::current();
            if (self != nullptr) (void)self->consume_wake_pending();
        }
        return status_;
    }

    /// Локальный таймаут: снимаем себя с ожидания ДО post(), чтобы post()
    /// не разбудил текущую задачу (иначе wake_pending остаётся и следующий
    /// sleep_for/block_on вернётся сразу).
    Status local_timeout(bool parked) noexcept {
        const TaskHandler self = kernel::current();
        const TaskHandler prev = waiting_.exchange(nullptr, MemoryOrderAcqRel);
        if (done()) {
            if (parked && prev == nullptr && self != nullptr) {
                (void)self->consume_wake_pending();
            }
            return status_;
        }
        if (claim_on_timeout_) {
            (void)post(Completion{Status::Timeout, transferred_});
        }
        return Status::Timeout;
    }

    Status wait_without_task() noexcept {
        for (;;) {
            if (done()) return finish_success(false);
            if (spin_budget_ == 0u) {
                return local_timeout(false);
            }
            --spin_budget_;
            do_poll();
            if (done()) return finish_success(false);
            kernel::yield();
        }
    }

    Status wait_with_budget() noexcept {
        for (;;) {
            if (done()) return finish_success(false);
            if (spin_budget_ == 0u) {
                return local_timeout(false);
            }
            --spin_budget_;
            do_poll();
            if (done()) return finish_success(false);
            kernel::yield();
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
    /// Заявка на единственное завершение; done_ публикуется после результата.
    atomic_bool claimed_{false};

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
    /// Локальный таймаут завершает операцию; wait_for() снимает защёлку.
    bool          claim_on_timeout_ = true;

    atomic_t<TaskHandler> waiting_{nullptr};
};

} // namespace embed::async
