// Карта generic-платы STM32F407. Общая таблица F4/G4 — boards/common/m4_generic_pins.hpp;
// здесь только каналы ADC1 F407 (RM0090): PA1 — IN1, PB0 — IN8.
#pragma once

#include "boards/common/m4_generic_pins.hpp"

namespace board {

inline constexpr PinMap<20> kPins = make_m4_generic_pins<1u, 8u>();

static_assert(kPins.valid(), "f407_generic: конфликт или незаданный пин в карте");

} // namespace board
