#pragma once
// Модель перехода на другую прошивку: на хосте прыжок невозможен, поэтому
// фиксируется его результат и вектор сброса для проверки правдоподобия образа.
#include "../../os/iplatform.hpp"

namespace embed::mock_platform {

// Границы RAM «кристалла» (20 КБ, как у STM32F103RB).
inline constexpr uint32_t kRamBase = 0x20000000u;
inline constexpr uint32_t kRamSize = 20u * 1024u;

struct BootModel {
    uint32_t jumped_to = 0u;      // 0 — не прыгали
    uint32_t jumps = 0u;
    uint32_t vectors = 0u;        // записанное в VTOR
    bool irq_disabled = false;
    bool systick_stopped = false; // иначе тик увёл бы в таблицу прежнего образа
    bool jump_fails = false;      // проверка правдоподобия обязана провалиться

    void reset() noexcept {
        jumped_to = 0u;
        jumps = 0u;
        vectors = 0u;
        irq_disabled = false;
        systick_stopped = false;
        jump_fails = false;
    }
};

BootModel& boot_model() noexcept;

// Таблица контракта для platform::ops().
const platform::BootOps& mock_boot_ops() noexcept;

} // namespace embed::mock_platform
