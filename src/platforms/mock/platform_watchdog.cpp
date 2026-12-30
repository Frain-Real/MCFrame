// platform::WatchdogOps для mock-сборки: модель из platform_watchdog_mock.hpp.
#include "platform_watchdog_mock.hpp"

namespace embed::mock_platform {

WatchdogModel& watchdog_model() noexcept {
    static WatchdogModel m;
    return m;
}

} // namespace embed::mock_platform

namespace embed::platform {

namespace {

using embed::mock_platform::WatchdogModel;
using embed::mock_platform::watchdog_model;

uint32_t mock_wd_caps() OS_PLATFORM_FN {
    return watchdog_model().caps;
}

uint32_t mock_wd_closest_timeout_ms(uint32_t requested_ms) OS_PLATFORM_FN {
    const WatchdogModel& m = watchdog_model();
    if (requested_ms == 0u || m.timeout_step_ms == 0u) return 0u;

    // Вверх, а не к ближайшему: сработавший раньше срока таймер не даст
    // записать причину просрочки.
    const uint32_t steps = (requested_ms + m.timeout_step_ms - 1u) / m.timeout_step_ms;
    const uint64_t rounded = static_cast<uint64_t>(steps) * m.timeout_step_ms;

    if (m.max_timeout_ms != 0u && rounded > m.max_timeout_ms) return 0u;
    return static_cast<uint32_t>(rounded);
}

bool mock_wd_start(uint32_t timeout_ms) OS_PLATFORM_FN {
    WatchdogModel& m = watchdog_model();
    ++m.start_calls;
    if (!m.start_ok || timeout_ms == 0u) return false;

    m.started    = true;
    m.timeout_ms = timeout_ms;
    m.since_kick_ms = 0u;
    return true;
}

void mock_wd_kick() OS_PLATFORM_FN {
    WatchdogModel& m = watchdog_model();
    ++m.kick_calls;
    m.since_kick_ms = 0u;
}

bool mock_wd_stop() OS_PLATFORM_FN {
    WatchdogModel& m = watchdog_model();
    ++m.stop_calls;

    // Как IWDG: не останавливается, пока платформа не заявила обратное.
    if ((m.caps & static_cast<uint32_t>(WatchdogCaps::Stoppable)) == 0u) return false;
    m.started = false;
    return true;
}

bool mock_wd_note_write(uint32_t index, uint16_t value) OS_PLATFORM_FN {
    WatchdogModel& m = watchdog_model();
    if ((m.caps & static_cast<uint32_t>(WatchdogCaps::BackupNote)) == 0u) return false;
    if (index >= WatchdogModel::kNoteRegs) return false;
    m.notes[index] = value;
    return true;
}

uint16_t mock_wd_note_read(uint32_t index) OS_PLATFORM_FN {
    WatchdogModel& m = watchdog_model();
    if (index >= WatchdogModel::kNoteRegs) return 0u;
    return m.notes[index];
}

uint32_t mock_wd_read_reset_cause() OS_PLATFORM_FN {
    WatchdogModel& m = watchdog_model();
    ++m.cause_reads;
    const uint32_t flags = m.reset_cause_flags;
    // RCC_CSR на железе сбрасывает флаги при чтении — модель делает то же.
    m.reset_cause_flags = 0u;
    return flags;
}

const WatchdogOps kMockWatchdogOps{
    &mock_wd_caps,
    &mock_wd_closest_timeout_ms,
    &mock_wd_start,
    &mock_wd_kick,
    &mock_wd_stop,
    &mock_wd_note_write,
    &mock_wd_note_read,
    &mock_wd_read_reset_cause,
};

} // namespace

const WatchdogOps& mock_watchdog_ops() noexcept { return kMockWatchdogOps; }

} // namespace embed::platform
