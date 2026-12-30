// Таймер, колбэк которого исполняется не в прерывании, а в задаче WorkQueue.
#pragma once

#include "timer.hpp"
#include "../config/time_config.hpp"
#include "../core/work/work_queue.hpp"
#include "../core/primitives/types.hpp"

namespace embed {

template <Size N>
class DeferredTimer {
    using Timer = config::OsTimer;

    /// Состояние живёт за счёт ссылок: у таймера и у каждой поставленной
    /// работы. remove() помечает его неактивным, а запоздавший invoke()
    /// лишь вернёт ссылку, не трогая мёртвый DeferredTimer.
    struct State {
        Callback_h    cb = nullptr;
        void*         arg = nullptr;
        WorkQueue<N>* wq = nullptr;
        uint32_t      refs = 0u;
        bool          active = false;
        atomic_t<uint32_t> dropped{0u};
    };

    // Слотов TimerModule плюс запас для ещё не исполненных работ.
    static constexpr Size kMaxStates =
        static_cast<Size>(MCFRAME_TIMER_COUNT) + 4u;

    static inline State states_[kMaxStates]{};

    State*             state_ = nullptr;
    Timer::TimerHandle handle_{};
    bool               created_ = false;
    uint32_t           last_dropped_ = 0u;

    static void release_locked(State* s) noexcept {
        if (s == nullptr) return;
        if (s->refs > 0u) --s->refs;
        if (s->refs == 0u) {
            s->active = false;
            s->cb = nullptr;
            s->arg = nullptr;
            s->wq = nullptr;
        }
    }

    static State* acquire_locked(WorkQueue<N>* wq, Callback_h cb,
                                 void* arg) noexcept {
        for (Size i = 0u; i < kMaxStates; ++i) {
            State& s = states_[i];
            if (s.refs != 0u) continue;
            s.cb = cb;
            s.arg = arg;
            s.wq = wq;
            s.refs = 1u;
            s.active = true;
            s.dropped.store(0u, MemoryOrderRelaxed);
            return &s;
        }
        return nullptr;
    }

    static void invoke(void* ctx) noexcept {
        auto* s = static_cast<State*>(ctx);
        Callback_h cb = nullptr;
        void* arg = nullptr;
        {
            Lock l;
            if (s->active) {
                cb = s->cb;
                arg = s->arg;
            }
        }
        if (cb != nullptr) cb(arg);
        {
            Lock l;
            release_locked(s);
        }
    }

    static void on_timer(void* ctx) noexcept {
        auto* s = static_cast<State*>(ctx);
        WorkQueue<N>* wq = nullptr;
        {
            Lock l;
            if (!s->active || s->wq == nullptr) return;
            wq = s->wq;
            ++s->refs;              // ссылка для работы
        }
        if (wq->post_from_isr(&invoke, s)) return;

        // Очередь переполнена: учитываем потерю.
        Lock l;
        (void)s->dropped.fetch_add(1u, MemoryOrderRelaxed);
        release_locked(s);
    }

public:
    DeferredTimer() noexcept = default;
    DeferredTimer(const DeferredTimer&)            = delete;
    DeferredTimer& operator=(const DeferredTimer&) = delete;

    ~DeferredTimer() noexcept {
        if (created_) (void)remove();
    }

    /// WorkQueue и DeferredTimer обязаны жить дольше таймера (и его работ).
    Status create(WorkQueue<N>& wq, uint32_t period_ms, bool periodic,
                  Callback_h cb, void* arg = nullptr) noexcept {
        if (created_) return Status::AlreadyExists;
        if (cb == nullptr) return Status::InvalidArg;

        State* s = nullptr;
        {
            Lock l;
            s = acquire_locked(&wq, cb, arg);
            if (s == nullptr) return Status::NoMemory;
            state_ = s;
        }

        const Status st = Timer::CreateTimer(period_ms, periodic, &on_timer,
                                             s, handle_);
        if (st != Status::Ok) {
            Lock l;
            release_locked(s);
            state_ = nullptr;
            return st;
        }
        created_ = true;
        return Status::Ok;
    }

    Status start() noexcept {
        if (!created_) return Status::Unavailable;
        return Timer::StartTimer(handle_);
    }

    Status stop() noexcept {
        if (!created_) return Status::Unavailable;
        return Timer::StopTimer(handle_);
    }

    Status remove() noexcept {
        if (!created_) return Status::Unavailable;

        // После RemoveTimer() новых on_timer уже не будет.
        const Status st = Timer::RemoveTimer(handle_);

        {
            Lock l;
            State* s = state_;
            if (s != nullptr) {
                s->active = false;
                s->cb = nullptr;
                s->arg = nullptr;
                s->wq = nullptr;
                last_dropped_ = s->dropped.load(MemoryOrderRelaxed);
                release_locked(s);   // ссылка самого таймера
            }
            state_ = nullptr;
        }
        created_ = false;

        return st;
    }

    bool created() const noexcept { return created_; }

    uint32_t dropped() const noexcept {
        Lock l;
        if (state_ != nullptr) {
            return state_->dropped.load(MemoryOrderRelaxed);
        }
        return last_dropped_;
    }
};

}
