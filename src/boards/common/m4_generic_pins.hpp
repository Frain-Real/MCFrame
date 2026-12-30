// Общая карта пинов generic-плат STM32F407/STM32G431 (M4F).
//
// AF-номера у F4/G4 совпадают (RM0090/RM0440): USART1/2 — AF7, SPI1/2 — AF5,
// I2C1/2 — AF4, TIM2 — AF1. Различаются только каналы ADC1 (нумерация каналов
// у F4 и G4 своя), поэтому они передаются параметрами шаблона.
#pragma once

#include "boards/pin_map.hpp"

namespace board {

/// Собрать общую таблицу пинов; Adc1In* — номера каналов ADC1 для PA1 и PB0.
template <uint8_t Adc1Pa1, uint8_t Adc1Pb0>
constexpr PinMap<20> make_m4_generic_pins() noexcept {
    return PinMap<20>{{
        {Pin{Port::A, 9u},  Signal::UartTx, 1u, 7u, 0u},   // USART1
        {Pin{Port::A, 10u}, Signal::UartRx, 1u, 7u, 0u},
        {Pin{Port::A, 2u},  Signal::UartTx, 2u, 7u, 0u},   // USART2
        {Pin{Port::A, 3u},  Signal::UartRx, 2u, 7u, 0u},
        {Pin{Port::A, 5u},  Signal::SpiSck,  1u, 5u, 0u},  // SPI1
        {Pin{Port::A, 6u},  Signal::SpiMiso, 1u, 5u, 0u},
        {Pin{Port::A, 7u},  Signal::SpiMosi, 1u, 5u, 0u},
        {Pin{Port::A, 4u},  Signal::SpiCs,   1u, 0u, 0u},
        {Pin{Port::B, 13u}, Signal::SpiSck,  2u, 5u, 0u},  // SPI2
        {Pin{Port::B, 14u}, Signal::SpiMiso, 2u, 5u, 0u},
        {Pin{Port::B, 15u}, Signal::SpiMosi, 2u, 5u, 0u},
        {Pin{Port::B, 12u}, Signal::SpiCs,   2u, 0u, 0u},
        {Pin{Port::B, 6u},  Signal::I2cScl,  1u, 4u, 0u},  // I2C1
        {Pin{Port::B, 7u},  Signal::I2cSda,  1u, 4u, 0u},
        {Pin{Port::B, 10u}, Signal::I2cScl,  2u, 4u, 0u},  // I2C2
        {Pin{Port::B, 11u}, Signal::I2cSda,  2u, 4u, 0u},
        {Pin{Port::A, 0u},  Signal::Pwm,     2u, 1u, 1u},  // PWM TIM2_CH1
        {Pin{Port::A, 1u},  Signal::Adc,     1u, 0u, Adc1Pa1},
        {Pin{Port::B, 0u},  Signal::Adc,     1u, 0u, Adc1Pb0},
        {Pin{Port::C, 13u}, Signal::Led,     0u, 0u, 0u},  // LED
    }};
}

} // namespace board
