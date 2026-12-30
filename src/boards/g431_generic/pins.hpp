// Карта generic-платы STM32G431 (M4F, 128 КБ Flash / 32 КБ RAM).
// Общая таблица F4/G4 — boards/common/m4_generic_pins.hpp; здесь только каналы
// ADC1 G431 (RM0440): PA1 — IN2, PB0 — IN15.
#pragma once

#include "boards/common/m4_generic_pins.hpp"

namespace board {

inline constexpr PinMap<20> kPins = make_m4_generic_pins<2u, 15u>();

static_assert(kPins.valid(), "g431_generic: конфликт или незаданный пин в карте");

} // namespace board
