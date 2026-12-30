#pragma once
// Модель сторожевого таймера для тестов на ПК: ступень таймаута (как у IWDG),
// необратимость stop(), резервные регистры, переживающие сброс. Процесс не
// сбрасывается — считается число срабатываний (expired()).
#include "../../os/iplatform.hpp"

namespace embed::mock_platform {

struct WatchdogModel {
    uint32_t caps =
        static_cast<uint32_t>(platform::WatchdogCaps::Hardware) |
        static_cast<uint32_t>(platform::WatchdogCaps::ResetCause) |
        static_cast<uint32_t>(platform::WatchdogCaps::BackupNote);

    // Ступень дискретности таймаута, мс (как предделитель IWDG).
    uint32_t timeout_step_ms = 100u;
    // Верхний предел таймаута (0 — без предела).
    uint32_t max_timeout_ms  = 20000u;
    // Старт «железа» разрешён (false — моделируем отказ запуска).
    bool     start_ok = true;

    // Причина последнего сброса, которую вернёт read_reset_cause().
    uint32_t reset_cause_flags = 0u;
    // Сколько резервных регистров доступно.
    static constexpr uint32_t kNoteRegs = 10u;

    bool     started      = false;
    uint32_t timeout_ms   = 0u;   ///< фактически установленный таймаут
    uint32_t start_calls  = 0u;
    uint32_t kick_calls   = 0u;
    uint32_t stop_calls   = 0u;
    uint32_t cause_reads  = 0u;
    uint16_t notes[kNoteRegs]{};

    // Прошло мс с последнего кормления; тест продвигает время через advance().
    uint32_t since_kick_ms = 0u;
    // Сколько раз таймер «сработал бы» (превышен таймаут без кормления).
    uint32_t expired = 0u;

    // Продвинуть время: запущенный таймер без кормления дольше таймаута — сброс.
    void advance(uint32_t ms) noexcept {
        if (!started) return;
        since_kick_ms += ms;
        if (timeout_ms != 0u && since_kick_ms >= timeout_ms) {
            ++expired;
            since_kick_ms = 0u;      // после сброса таймер начинается заново
            started = false;
        }
    }

    // Сброс между тестами; resetNotes == false сохраняет резервные регистры.
    void reset(bool resetNotes = true) noexcept {
        started = false;
        timeout_ms = 0u;
        start_calls = kick_calls = stop_calls = cause_reads = 0u;
        since_kick_ms = 0u;
        expired = 0u;
        if (resetNotes) {
            for (auto& n : notes) n = 0u;
        }
    }
};

// Единственный экземпляр модели (пишет платформа, читает тест).
WatchdogModel& watchdog_model() noexcept;

} // namespace embed::mock_platform
