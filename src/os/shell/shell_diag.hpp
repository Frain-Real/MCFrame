// shell_diag.hpp
// ---------------------------------------------------------------------------
// Опциональные диагностические команды: `power` и `net status`.
//
// Ядро знает только об энергосбережении, RTC-фасаде и стороже. Сеть
// разложена по отдельным драйверам (DHCP, DNS, W5500, RNDIS, lwIP), единой
// таблицы «link/DHCP/DNS/route» в ОС нет. Поэтому приложение передаёт
// провайдер — функции, которые заполняют фактические данные. Без провайдера
// команда честно сообщает, что статус недоступен, а не печатает выдумку.
// Провайдер один на прошивку (последняя регистрация заменяет предыдущую):
// диагностика относится к системе, а не к конкретной консоли.
// ---------------------------------------------------------------------------
#pragma once

#include "shell.hpp"
#include "../power/power.hpp"
#include "../time/rtc.hpp"
#include "../watchdog/watchdog.hpp"

namespace embed::shell {

/// Фактический статус сети, который заполняет приложение.
/// Строки — статические или живущие дольше вызова; nullptr означает
/// «неизвестно» и печатается как таковое.
struct NetStatus {
    const char* link    = nullptr;   ///< up / down
    const char* iface   = nullptr;   ///< имя интерфейса
    const char* dhcp    = nullptr;   ///< bound / disabled / searching
    const char* address = nullptr;   ///< выданный IP-адрес
    const char* gateway = nullptr;   ///< маршрут по умолчанию
    const char* dns     = nullptr;   ///< сервер(ы) DNS
    const char* detail  = nullptr;   ///< пояснение к последней ошибке
    Status      last_error = Status::Ok;
    bool        has_last_error = false;
};

/// Провайдеры, которых нет в ядре как единого API.
struct Diagnostics {
    void* ctx = nullptr;

    /// Заполнить NetStatus. false — статус недоступен (можно заполнить
    /// detail и last_error, чтобы объяснить почему).
    bool (*net_status)(void* ctx, NetStatus& out) noexcept = nullptr;

    /// Источник тактирования RTC (например, "LSE" или "LSI"). nullptr —
    /// показать только имя backend и пометить источник неизвестным.
    const char* (*rtc_source)(void* ctx) noexcept = nullptr;

    /// Последняя причина пробуждения/сброса в терминах платы (например,
    /// "RTC alarm"). nullptr — взять причину сброса из watchdog::Service.
    const char* (*wake_reason)(void* ctx) noexcept = nullptr;
};

namespace diag_detail {

inline Diagnostics& providers() noexcept {
    static Diagnostics d;
    return d;
}

inline const char* skip_spaces(const char* p) noexcept {
    while (*p == ' ' || *p == '\t') ++p;
    return p;
}

inline bool word_is(const char* p, const char* word, Size len) noexcept {
    for (Size i = 0u; i < len; ++i) {
        if (p[i] != word[i]) return false;
    }
    const char next = p[len];
    return next == '\0' || next == ' ' || next == '\t';
}

inline void write_field(Console& c, const char* name, const char* value) noexcept {
    c.write(name);
    c.write(value != nullptr ? value : "unknown");
}

inline void write_reset_cause(Console& c, uint32_t cause) noexcept {
    static constexpr uint32_t kBits[] = {
        static_cast<uint32_t>(platform::ResetCause::PowerOn),
        static_cast<uint32_t>(platform::ResetCause::Pin),
        static_cast<uint32_t>(platform::ResetCause::Software),
        static_cast<uint32_t>(platform::ResetCause::IndependentWatchdog),
        static_cast<uint32_t>(platform::ResetCause::WindowWatchdog),
        static_cast<uint32_t>(platform::ResetCause::LowPower),
    };
    static constexpr const char* kNames[] = {
        "power-on", "pin reset", "software reset",
        "independent watchdog", "window watchdog", "low-power wake",
    };
    bool first = true;
    for (Size i = 0u; i < sizeof(kBits) / sizeof(kBits[0]); ++i) {
        if ((cause & kBits[i]) == 0u) continue;
        if (!first) c.write(" + ");
        c.write(kNames[i]);
        first = false;
    }
    if (first) c.write("unknown");
}

inline void write_last_error(Console& c, const NetStatus& st) noexcept {
    if (!st.has_last_error) return;
    c.write("net: last error: ");
    c.write(status_text(st.last_error));
    c.write(" [code ");
    c.write_u32(static_cast<uint32_t>(st.last_error));
    c.write("]");
    if (st.detail != nullptr) {
        c.write(" - ");
        c.write(st.detail);
    }
    c.write("\n");
}

} // namespace diag_detail

/// Задать/заменить провайдеры диагностики (одни на прошивку).
inline void set_diagnostics_provider(const Diagnostics& diag) noexcept {
    diag_detail::providers() = diag;
}

inline void cmd_power(Console& c, const char* args) noexcept {
    const char* p = diag_detail::skip_spaces(args != nullptr ? args : "");
    if (*p != '\0') {
        c.write("usage: power\n");
        return;
    }

    auto& svc = power::Supervisor::instance();
    const power::Stats st = svc.stats();
    const Diagnostics& diag = diag_detail::providers();

    c.write("power: initialized=");
    c.write(svc.initialized() ? "yes" : "no");
    c.write(" profile=");
    c.write(svc.profile() == power::Profile::LowPower ? "low-power" : "performance");
    c.write(" sysclk_hz=");
    c.write_u32(svc.sysclk_hz());
    c.write(" last_mode=");
    switch (svc.last_mode()) {
        case power::Mode::Run:       c.write("run"); break;
        case power::Mode::Sleep:     c.write("sleep"); break;
        case power::Mode::DeepSleep: c.write("deep-sleep"); break;
    }
    c.write("\n");

    c.write("power: load=");
    c.write_u32(st.load_percent);
    c.write("% peak=");
    c.write_u32(st.peak_load_percent);
    c.write("% avg=");
    c.write_u32(st.avg_load_percent);
    c.write("% keep_awake=");
    c.write_u32(svc.keep_awake_count());
    c.write("\n");

    c.write("power: sleep_entries=");
    c.write_u32(st.sleep_entries);
    c.write(" deep_sleep_entries=");
    c.write_u32(st.deep_sleep_entries);
    c.write(" deep_sleep_ms=");
    c.write_u32(st.deep_sleep_ms);
    c.write("\n");

    c.write("power: refused_short=");
    c.write_u32(st.refused_short);
    c.write(" refused_keep_awake=");
    c.write_u32(st.refused_keep_awake);
    c.write(" refused_no_source=");
    c.write_u32(st.refused_no_source);
    c.write(" deep_sleep_failed=");
    c.write_u32(st.deep_sleep_failed);
    c.write("\n");

    const char* backend = rtc::WallClock::instance().backend_name();
    const char* source = (diag.rtc_source != nullptr) ? diag.rtc_source(diag.ctx) : nullptr;
    if (backend == nullptr) {
        c.write("power: rtc backend=not attached");
    } else {
        c.write("power: rtc backend=");
        c.write(backend);
    }
    c.write(" source=");
    c.write(source != nullptr ? source : "unknown");
    if (source == nullptr) c.write(" (no rtc_source provider)");
    c.write("\n");

    c.write("power: last wake reason=");
    const char* wake = (diag.wake_reason != nullptr) ? diag.wake_reason(diag.ctx) : nullptr;
    if (wake != nullptr) {
        c.write(wake);
    } else {
        diag_detail::write_reset_cause(c,
            watchdog::Service::instance().reset_cause());
    }
    c.write("\n");
}

inline void cmd_net(Console& c, const char* args) noexcept {
    const char* p = diag_detail::skip_spaces(args != nullptr ? args : "");
    if (*p != '\0') {
        if (!diag_detail::word_is(p, "status", 6u)) {
            c.write("usage: net status\n");
            return;
        }
        p = diag_detail::skip_spaces(p + 6u);
        if (*p != '\0') {
            c.write("usage: net status\n");
            return;
        }
    }

    const Diagnostics& diag = diag_detail::providers();
    if (diag.net_status == nullptr) {
        c.write("net: no status provider configured "
                "(link/DHCP/DNS/route are app-specific)\n");
        return;
    }

    NetStatus st{};
    if (!diag.net_status(diag.ctx, st)) {
        c.write("net: status unavailable");
        if (st.detail != nullptr) {
            c.write(" - ");
            c.write(st.detail);
        }
        c.write("\n");
        diag_detail::write_last_error(c, st);
        return;
    }

    c.write("net: ");
    diag_detail::write_field(c, "link=", st.link);
    c.write(" ");
    diag_detail::write_field(c, "iface=", st.iface);
    c.write("\n");
    c.write("net: ");
    diag_detail::write_field(c, "dhcp=", st.dhcp);
    c.write(" ");
    diag_detail::write_field(c, "address=", st.address);
    c.write("\n");
    c.write("net: ");
    diag_detail::write_field(c, "gateway=", st.gateway);
    c.write(" ");
    diag_detail::write_field(c, "dns=", st.dns);
    c.write("\n");
    if (st.detail != nullptr) {
        c.write("net: detail=");
        c.write(st.detail);
        c.write("\n");
    }
    diag_detail::write_last_error(c, st);
}

inline void add_diagnostics_commands(Console& c) noexcept {
    static const Command cmds[] = {
        {"power", "power state, RTC source and last wake reason", &cmd_power},
        {"net", "network status: link/DHCP/DNS/route (app provider)", &cmd_net},
    };
    (void)c.add(cmds, 2u);
}

/// Удобная форма: задать провайдеров и сразу добавить команды.
inline void add_diagnostics_commands(Console& c, const Diagnostics& diag) noexcept {
    set_diagnostics_provider(diag);
    add_diagnostics_commands(c);
}

} // namespace embed::shell
