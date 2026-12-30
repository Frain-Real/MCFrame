// platforms/stm32/boot_stm32.hpp
#pragma once
// Переход к образу прошивки на STM32F1 (Cortex-M3), без возврата.
// Порядок: запретить PRIMASK, остановить SysTick, сбросить pending в NVIC
// (ICPR), поставить VTOR, взять SP из первого слова образа, перейти на reset
// из второго слова (снять бит Thumb). Периферию не деинициализируем: новый
// образ инициализирует её сам.

#include "../../os/iplatform.hpp"

namespace embed::stm32::boot {

// Адрес текущей таблицы векторов (SCB->VTOR): по нему видно слот.
uint32_t image_base() noexcept;

// Похож ли [addr, addr+capacity) на образ: SP в RAM и выровнен, reset внутри
// участка и с битом Thumb.
bool image_plausible(uint32_t addr, uint32_t capacity) noexcept;

// Передать управление образу; на МКУ не возвращается (если образ годен).
bool jump(uint32_t addr) noexcept;

// Переставить таблицу векторов (VTOR).
void relocate_vectors(uint32_t addr) noexcept;

// Таблица для platform::ops().
const platform::BootOps& ops() noexcept;

} // namespace embed::stm32::boot
