// platforms/stm32/watchdog_stm32.hpp
#pragma once
// IWDG STM32F103, причина последнего сброса и отметки в BKP. IWDG, а не WWDG:
// тактируется от LSI и работает в Stop/Standby (WWDG от PCLK1 в Stop стоит).
// После 0xCCCC в IWDG_KR остановить его можно только сбросом питания, поэтому
// сервис запускает его в конце старта (watchdog::Service::start), а не в init().
// LSI 30–60 кГц (DS5319): таймаут считается по 60 кГц — гарантированный
// минимум; на типичных 40 кГц он в 1.5 раза длиннее.

#include "stm32_regs.hpp"
#include "../../os/common.hpp"

#include <cstdint>

namespace embed::stm32::watchdog {

// См. platform::WatchdogOps.
uint32_t caps() noexcept;
uint32_t closest_timeout_ms(uint32_t requested_ms) noexcept;
bool     start(uint32_t timeout_ms) noexcept;
void     kick() noexcept;
bool     stop() noexcept;
bool     note_write(uint32_t index, uint16_t value) noexcept;
uint16_t note_read(uint32_t index) noexcept;
uint32_t read_reset_cause() noexcept;

uint32_t kicks() noexcept;
uint32_t timeout_ms() noexcept;
bool     running() noexcept;      // таймер запущен (необратимо)
bool     last_start_failed() noexcept;

// Резервных регистров у STM32F103RB — 10.
constexpr uint32_t kNoteRegs = 10u;

} // namespace embed::stm32::watchdog
