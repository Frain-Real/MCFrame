// platforms/stm32/power_stm32.hpp
#pragma once
// Энергосбережение STM32F103: Sleep (WFI), DeepSleep (STOP + RTC) и профиль
// частоты. Регистры — только через stm32_regs.hpp, поэтому код собирается и
// для хостового набора (stm32_regs_fake.hpp).
// Deep sleep: остановить SysTick, запрограммировать будильник RTC на now+max_ms
// (округление вверх до секунды), разрешить EXTI17 в NVIC, LPDS/PDDS=0,
// SLEEPDEEP, WFI. После выхода снять PWR WUF/EXTI PR/RTC ALRF, восстановить
// тактирование (после STOP — HSI 8 МГц) и тик, вернуть время сна по RTC.
// Время сна измеряется по счётчику и делителю RTC (с точностью до периода
// RTCCLK) без переоценки на границе секунды; остаток тика SysTick сохраняется.
// Пробуждение только по RTC-будильнику: без него STOP был бы вечным.
// На реальной плате не измерялось — ток и время пробуждения проверять самому.

#include "stm32_regs.hpp"
#include "../../os/common.hpp"   // Status

#include <cstdint>

// Глубокий сон только по явному флагу: -DMCFRAME_STM32_DEEP_SLEEP=1.
// По умолчанию 0: источник пробуждения (LSE/LSI) нужно проверить на плате.
#ifndef MCFRAME_STM32_DEEP_SLEEP
#define MCFRAME_STM32_DEEP_SLEEP 0
#endif

namespace embed::stm32::power {

// LSE (32.768 кГц, кварц) точен, но требует кварца; LSI (~40 кГц, RC) есть
// всегда, но уезжает на десятки процентов.
enum class RtcClock : uint8_t { Lse = 0u, Lsi = 1u };

struct Config {
    // Профиль частоты на старте (до OsTimer::Start).
    platform::PowerProfile profile = platform::PowerProfile::Performance;

    // Включать глубокий сон (STOP); по умолчанию выключен.
    bool     deep_sleep_enabled = false;

    // Тактирование RTC для будильника.
    RtcClock rtc_clock = RtcClock::Lsi;

    // Запас к времени сна, мс; при округлении будильника вверх до секунды
    // запас >=1000 мс исключает раннее пробуждение.
    uint32_t wake_slack_ms = 1100u;

    // LPDS=1 в STOP: ток падает до единиц мкА, но выход из сна дольше.
    bool     low_power_regulator = true;
};

// Применяет профиль частоты и готовит RTC; вызывать до OsTimer::Init/Start.
Status init(const Config& cfg) noexcept;

// Текущая конфигурация (для отчётов приложения).
const Config& config() noexcept;

platform::PowerProfile profile() noexcept;
uint32_t sysclk_hz() noexcept;

// См. platform::PowerOps.
uint32_t caps() noexcept;
uint32_t set_profile(uint32_t profile) noexcept;
uint32_t deep_sleep_horizon_ms() noexcept;
uint32_t deep_sleep_granularity_ms() noexcept;
uint32_t deep_sleep(uint32_t max_ms) noexcept;

uint32_t deep_sleep_entries() noexcept;
uint32_t deep_sleep_total_ms() noexcept;
uint32_t deep_sleep_failures() noexcept;
// Последняя ошибка подготовки сна (0 — ошибок не было).
Status   last_error() noexcept;

#if MCFRAME_STM32_DEEP_SLEEP
// RTCAlarm_IRQHandler: снимает флаги. Выход из STOP происходит до вызова,
// обработчик — уборка.
void on_alarm_irq() noexcept;
#endif

} // namespace embed::stm32::power
