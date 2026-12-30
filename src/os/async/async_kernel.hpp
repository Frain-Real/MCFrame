#pragma once
// Адаптер «асинхронный I/O -> планировщик и время»; безопасен до старта планировщика.

#include "../core/primitives/mutex.hpp"   // sched_api: current/block_on/unblock_one/wake/yield
#include "../config/time_config.hpp"
#include "../power/power.hpp"             // удержание системы от глубокого сна

namespace embed::async::kernel {

/// Текущая задача либо nullptr.
inline TaskHandler current() noexcept {
    return sched_api::current();
}

/// Есть ли контекст задачи (можно усыпить).
inline bool in_task() noexcept {
    return sched_api::current() != nullptr;
}

/// Заблокировать текущую задачу на ticks тиков (0 — без таймаута).
inline Status block_on(void* obj, uint32_t ticks) noexcept {
    return sched_api::block_on(obj, ticks);
}

/// Разбудить задачу; безопасно из прерывания (без критической секции).
inline bool wake(TaskHandler t) noexcept {
    return sched_api::wake(t);
}

/// Уступить процессор, оставаясь готовым.
inline void yield() noexcept {
    sched_api::yield();
}

/// Доступно ли монотонное время (таймер запущен).
inline bool has_time() noexcept {
    return config::OsTimer::TimeAvailable();
}

/// Монотонное время, мс.
inline uint64_t time_ms() noexcept {
    return config::OsTimer::NowMs();
}

// Удержание от глубокого сна на время ожидания периферии: в STOP тактирование гаснет
// и обмен не завершится; Sleep (WFI) при этом разрешён. Стоимость нулевая без супервизора.
struct KeepAwake {
    KeepAwake() noexcept : lease_(power::Supervisor::instance().keep_awake()) {}
    ~KeepAwake() noexcept = default;

    KeepAwake(const KeepAwake&)            = delete;
    KeepAwake& operator=(const KeepAwake&) = delete;
    KeepAwake(KeepAwake&&)                 = delete;
    KeepAwake& operator=(KeepAwake&&)      = delete;

/// Удерживается ли система прямо сейчас (диагностика/тесты).
    bool held() const noexcept { return lease_.held(); }

private:
    power::Supervisor::Lease lease_;
};

} // namespace embed::async::kernel
