#include "power.hpp"
#include "../log/log.hpp"

#include "../core/task/sheduler.hpp"

namespace embed::power {

namespace {

inline const platform::Ops& P() noexcept { return platform::ops(); }

inline constexpr uint32_t cap(platform::PowerCaps c) noexcept {
    return static_cast<uint32_t>(c);
}

} // namespace

uint32_t project_load_percent(uint32_t load_percent,
                              uint32_t from_hz,
                              uint32_t to_hz) noexcept {
    // Нулевая частота — «неизвестно»: вернуть вход.
    if (from_hz == 0u || to_hz == 0u || load_percent == 0u) return load_percent;

    // 64 бита: load_percent * from_hz переполняет 32-битный тип.
    const uint64_t projected = (static_cast<uint64_t>(load_percent) * from_hz) / to_hz;
    return (projected > 1000u) ? 1000u : static_cast<uint32_t>(projected);
}

Status Supervisor::apply_config(const Config& cfg) noexcept {
    const platform::PowerOps* pw = P().power;
    if (pw == nullptr || pw->caps == nullptr) return Status::NotSupported;

    Config c = cfg;
    if (c.window_ms == 0u) c.window_ms = 1000u;
    if (c.deep_sleep_min_ms == 0u) c.deep_sleep_min_ms = 1u;

    const uint32_t caps = pw->caps();

    if (c.allow_deep_sleep && (caps & cap(platform::PowerCaps::DeepSleep)) == 0u) {
        // Не поддерживаемый платформой DeepSleep нельзя тихо выключить.
        return Status::NotSupported;
    }

    if (c.profile != profile_) {
        // Смена частоты — только до старта системного тика.
        if (config::OsTimer::TimeAvailable()) return Status::Busy;

        if ((caps & cap(platform::PowerCaps::StaticProfile)) == 0u) {
            return Status::NotSupported;
        }
        const uint32_t hz = pw->set_profile(static_cast<uint32_t>(c.profile));
        if (hz == 0u) return Status::NotSupported;
        sysclk_hz_ = hz;
        profile_   = c.profile;
    } else if (sysclk_hz_ == 0u) {
        sysclk_hz_ = (pw->sysclk_hz != nullptr) ? pw->sysclk_hz() : 0u;
    }

    Lock lock;
    cfg_ = c;
    return Status::Ok;
}

Status Supervisor::init(const Config& cfg) noexcept {
    if (inited_) return Status::AlreadyExists;

    const Status st = apply_config(cfg);
    if (st != Status::Ok) return st;

    Lock lock;

    window_ms_      = 0u;
    window_busy_ms_ = 0u;
    window_idle_ms_ = 0u;
    windows_        = 0u;
    load_sum_       = 0u;
    last_load_      = 0u;
    peak_load_      = 0u;

    sleep_entries_      = 0u;
    deep_entries_       = 0u;
    deep_ms_            = 0u;
    refused_short_      = 0u;
    refused_keep_awake_ = 0u;
    refused_no_source_  = 0u;
    deep_failed_        = 0u;
    last_mode_          = Mode::Run;

    keep_awake_   = 0u;
    wake_hint_ms_ = 0u;

    inited_ = true;
    return Status::Ok;
}

Status Supervisor::configure(const Config& cfg) noexcept {
    if (!inited_) return Status::Unavailable;
    // Статистику не сбрасываем: меняется политика, а не измерение.
    return apply_config(cfg);
}

Supervisor::Lease Supervisor::keep_awake() noexcept {
    if (!inited_) return Lease(false);

    Lock lock;
    ++keep_awake_;
    return Lease(true);
}

void Supervisor::Lease::release() noexcept {
    if (!held_) return;
    held_ = false;

    Supervisor& s = Supervisor::instance();
    Lock lock;
    if (s.keep_awake_ > 0u) --s.keep_awake_;
}

void Supervisor::set_wake_hint_ms(uint32_t ms) noexcept {
    Lock lock;
    wake_hint_ms_ = ms;
}

Status Supervisor::add_sleep_limit(const SleepLimit& limit, void* ctx) noexcept {
    if (limit.limit_ms == nullptr) return Status::InvalidArg;

    Lock lock;
    for (uint32_t i = 0u; i < limit_count_; ++i) {
        if (limit_[i] == &limit && limit_ctx_[i] == ctx) return Status::AlreadyExists;
    }
    if (limit_count_ >= kMaxSleepLimits) return Status::NoMemory;

    limit_[limit_count_]     = &limit;
    limit_ctx_[limit_count_] = ctx;
    ++limit_count_;
    return Status::Ok;
}

void Supervisor::notify_slept(uint32_t slept_ms) noexcept {
    // Снимок таблицы под Lock, вызовы — без него: обработчик может быть тяжёлым.
    const SleepLimit* fn[kMaxSleepLimits]{};
    void*             ctx[kMaxSleepLimits]{};
    uint32_t          n = 0u;
    {
        Lock lock;
        n = limit_count_;
        for (uint32_t i = 0u; i < n; ++i) {
            fn[i]  = limit_[i];
            ctx[i] = limit_ctx_[i];
        }
    }
    for (uint32_t i = 0u; i < n; ++i) {
        if (fn[i] != nullptr && fn[i]->on_slept != nullptr) {
            fn[i]->on_slept(ctx[i], slept_ms);
        }
    }
}

uint32_t Supervisor::horizon_ms() noexcept {
    Lock lock;
    return horizon_locked();
}

uint32_t Supervisor::horizon_locked() const noexcept {
    uint32_t h = kNoDeadline;

    const uint32_t timer_ms = config::OsTimer::NextDeadlineMs();
    if (timer_ms < h) h = timer_ms;

    // Спящие задачи измеряют срок в тиках ОС.
    const uint32_t ticks = scheduler::instance().next_sleep_ticks();
    if (ticks != kNoDeadline) {
        uint32_t tick_ms = config::OsTimer::TickMs();
        if (tick_ms == 0u) tick_ms = 1u;
        const uint64_t ms = static_cast<uint64_t>(ticks) * tick_ms;
        const uint32_t capped = (ms >= kNoDeadline) ? kNoDeadline
                                                   : static_cast<uint32_t>(ms);
        if (capped < h) h = capped;
    }

    if (wake_hint_ms_ != 0u && wake_hint_ms_ < h) h = wake_hint_ms_;

    // Источники со своим сроком, невидимым ядру.
    for (uint32_t i = 0u; i < limit_count_; ++i) {
        const SleepLimit* l = limit_[i];
        if (l == nullptr || l->limit_ms == nullptr) continue;
        const uint32_t limit = l->limit_ms(limit_ctx_[i]);
        if (limit < h) h = limit;
    }
    return h;
}

void Supervisor::close_window_locked() noexcept {
    const uint32_t total = window_ms_;
    if (total == 0u) return;

    const uint32_t load = (window_busy_ms_ * 100u) / total;

    last_load_ = static_cast<uint8_t>(load > 100u ? 100u : load);
    if (last_load_ > peak_load_) peak_load_ = last_load_;
    load_sum_ += last_load_;
    ++windows_;

    window_ms_      = 0u;
    window_busy_ms_ = 0u;
    window_idle_ms_ = 0u;
}

void Supervisor::on_tick() noexcept {
    if (!inited_) return;

    const uint32_t tick_ms = config::OsTimer::TickMs();
    if (tick_ms == 0u) return;

    // Исполнялась ли в момент прерывания idle-задача.
    const bool idle = scheduler::instance().idle_running();

    Lock lock;
    if (window_ms_ > kNoDeadline - tick_ms) {
        // Защита счётчика окон от переполнения.
        close_window_locked();
    }
    window_ms_ += tick_ms;
    if (idle) window_idle_ms_ += tick_ms;
    else      window_busy_ms_ += tick_ms;

    if (window_ms_ >= cfg_.window_ms) close_window_locked();
}

void Supervisor::account_deep_sleep(uint32_t slept_ms) noexcept {
    {
        Lock lock;
        ++deep_entries_;
        deep_ms_   += slept_ms;
        last_mode_  = Mode::DeepSleep;
    }

    // SysTick в STOP не считал: сдвигаем время на измеренное платформой.
    const uint32_t tick_ms = config::OsTimer::TickMs();
    (void)config::OsTimer::AdvanceMs(slept_ms);

    if (tick_ms != 0u) {
        // Спящие задачи измеряют срок в тиках: без «догона» ждали бы столько же.
        scheduler::instance().advance_ticks(slept_ms / tick_ms);
    }

    // Источники со своим сроком узнают о сне после продвижения времени.
    notify_slept(slept_ms);
}

Supervisor::Plan Supervisor::plan_idle() noexcept {
    const platform::PowerOps* pw = P().power;
    Plan plan{};

    plan.mode = ((pw->caps() & cap(platform::PowerCaps::Sleep)) != 0u) ? Mode::Sleep
                                                                      : Mode::Run;

    if (!cfg_.allow_deep_sleep) return plan;

    // 0 — источник пробуждения не вооружён.
    const uint32_t plat_horizon = (pw->deep_sleep_horizon_ms != nullptr)
                                ? pw->deep_sleep_horizon_ms() : 0u;
    if (plat_horizon == 0u) {
        Lock lock;
        ++refused_no_source_;
        return plan;
    }

    Lock lock;
    if (keep_awake_ != 0u) {
        ++refused_keep_awake_;
        return plan;
    }

    uint32_t h = horizon_locked();
    if (h > plat_horizon) h = plat_horizon;
    if (cfg_.deep_sleep_max_ms != 0u && h > cfg_.deep_sleep_max_ms) {
        h = cfg_.deep_sleep_max_ms;
    }

    // Окупаемость STOP: гранулярность добавляется к порогу.
    const uint32_t granularity = (pw->deep_sleep_granularity_ms != nullptr)
                               ? pw->deep_sleep_granularity_ms() : 0u;
    if (h < cfg_.deep_sleep_min_ms + granularity) {
        ++refused_short_;
        return plan;
    }

    plan.mode     = Mode::DeepSleep;
    plan.sleep_ms = h;
    return plan;
}

void Supervisor::on_idle() noexcept {
    const platform::Ops& p = P();

    // До init() — платформенный idle.
    if (!inited_ || p.power == nullptr) {
        if (p.idle) p.idle();
        return;
    }

    Plan plan{};
    uint32_t slept = 0u;
    {
        // План и программирование будильника — одна критическая секция:
        // иначе ISR может вооружить более короткий таймер между ними.
        // WFI снимает маску только после возврата; прерывание всё равно
        // выводит ядро из STOP, даже если PRIMASK маскирует его обработку.
        Lock lock;
        plan = plan_idle();
        if (plan.mode == Mode::DeepSleep) {
            slept = (p.power->deep_sleep != nullptr)
                  ? p.power->deep_sleep(plan.sleep_ms) : 0u;
            if (slept == 0u) {
                ++deep_failed_;
                last_mode_ = Mode::Run;
            }
        }
    }

    if (plan.mode == Mode::DeepSleep) {
        if (slept > 0u) {
            account_deep_sleep(slept);
            return;
        }
        // Лог — без Lock: platform_log_line может ждать ITM/UART.
        log::write_u32(log::Level::Warn, "PWR", "deep_sleep_failed",
                       plan.sleep_ms);
    } else if (plan.mode == Mode::Run) {
        return;
    }

    {
        Lock lock;
        ++sleep_entries_;
        last_mode_ = Mode::Sleep;
    }
    if (p.idle) p.idle();
}

Stats Supervisor::stats() noexcept {
    Lock lock;

    Stats s{};
    s.windows           = windows_;
    s.window_ms         = window_ms_;
    s.busy_ms           = window_busy_ms_;
    s.idle_ms           = window_idle_ms_;
    s.load_percent      = last_load_;
    s.peak_load_percent = peak_load_;
    s.avg_load_percent  = (windows_ == 0u)
                        ? static_cast<uint8_t>(0u)
                        : static_cast<uint8_t>(load_sum_ / windows_);

    s.sleep_entries      = sleep_entries_;
    s.deep_sleep_entries = deep_entries_;
    s.deep_sleep_ms      = deep_ms_;

    s.refused_short      = refused_short_;
    s.refused_keep_awake = refused_keep_awake_;
    s.refused_no_source  = refused_no_source_;
    s.deep_sleep_failed  = deep_failed_;
    return s;
}

} // namespace embed::power
