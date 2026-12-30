#pragma once
// Модель энергосбережения для тестов на ПК: фиксирует порядок вызовов и
// аргументы, позволяет задать отсутствие источника пробуждения, грубый
// будильник, отказ входа в сон и фактически проспанное время.
#include "../../os/iplatform.hpp"

namespace embed::mock_platform {

struct PowerModel {
    uint32_t caps =
        static_cast<uint32_t>(platform::PowerCaps::Sleep) |
        static_cast<uint32_t>(platform::PowerCaps::DeepSleep) |
        static_cast<uint32_t>(platform::PowerCaps::StaticProfile);

    uint32_t performance_hz = 72000000u;   // профиль Performance
    uint32_t low_power_hz   = 8000000u;    // профиль LowPower
    uint32_t sysclk_hz      = 72000000u;   // текущая частота ядра

    // Сколько платформа гарантирует проспать; 0 — источник не вооружён,
    // глубокий сон недоступен (ошибочная конфигурация RTC/EXTI на МКУ).
    uint32_t deep_horizon_ms     = 0u;
    // Гранулярность будильника; 1000 мс — как RTC STM32F1.
    uint32_t deep_granularity_ms = 1000u;

    // false — платформа отказала во входе (deep_sleep вернул 0), хотя
    // горизонт гарантирован (например, незапустившийся RTC).
    bool     deep_enter    = true;
    // 0 — «спали ровно запрошенное время».
    uint32_t deep_slept_ms = 0u;

    uint32_t idle_calls      = 0u;   // вызовов Ops::idle (Sleep/WFI)
    uint32_t deep_calls      = 0u;   // попыток входа в DeepSleep
    uint32_t deep_critical_depth = 0u; // глубина критической секции при входе
    uint32_t last_request_ms = 0u;   // горизонт последней попытки
    uint32_t last_slept_ms   = 0u;   // результат последней попытки
    uint32_t profile_calls   = 0u;   // вызовов set_profile
    uint32_t last_profile    = 0u;   // аргумент последнего set_profile

    // Сбросить наблюдение, сохранив настройку «железа».
    void resetCounters() noexcept {
        idle_calls = deep_calls = deep_critical_depth = 0u;
        last_request_ms = last_slept_ms = 0u;
        profile_calls = last_profile = 0u;
    }
};

// Единственный экземпляр модели (пишет платформа, читает тест).
PowerModel& power_model() noexcept;

} // namespace embed::mock_platform
