#pragma once
// Адаптер «асинхронный I/O -> планировщик и время»; безопасен до старта планировщика.

#include "../core/primitives/mutex.hpp"
#include "../config/time_config.hpp"
#include "../power/power.hpp"

namespace embed::async::kernel {

inline TaskHandler current() noexcept {
    return sched_api::current();
}

inline bool in_task() noexcept {
    return sched_api::current() != nullptr;
}

/// 0 — без таймаута.
inline Status block_on(void* obj, uint32_t ticks) noexcept {
    return sched_api::block_on(obj, ticks);
}

/// Безопасно из прерывания (без критической секции).
inline bool wake(TaskHandler t) noexcept {
    return sched_api::wake(t);
}

inline void yield() noexcept {
    sched_api::yield();
}

inline bool has_time() noexcept {
    return config::OsTimer::TimeAvailable();
}

/// Монотонное время, мс.
inline uint64_t time_ms() noexcept {
    return config::OsTimer::NowMs();
}

// В STOP периферия остановится и обмен не завершится; Sleep (WFI) разрешён.
struct KeepAwake {
    KeepAwake() noexcept : lease_(power::Supervisor::instance().keep_awake()) {}
    ~KeepAwake() noexcept = default;

    KeepAwake(const KeepAwake&)            = delete;
    KeepAwake& operator=(const KeepAwake&) = delete;
    KeepAwake(KeepAwake&&)                 = delete;
    KeepAwake& operator=(KeepAwake&&)      = delete;

    bool held() const noexcept { return lease_.held(); }

private:
    power::Supervisor::Lease lease_;
};

} // namespace embed::async::kernel
