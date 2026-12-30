// Карта generic-платы STM32F103 (Blue Pill): BSP создаёт драйверы из неё,
// static_assert ловит конфликты. I2C2 (PB10/PB11) не объявлен: делит ноги с USART3.
#pragma once

#include "boards/pin_map.hpp"

namespace board {

inline constexpr PinMap<20> kPins = PinMap<20>{{
    {Pin{Port::A, 9u},  Signal::UartTx, 1u, 0u, 0u},   // USART1 (APB2)
    {Pin{Port::A, 10u}, Signal::UartRx, 1u, 0u, 0u},
    {Pin{Port::A, 2u},  Signal::UartTx, 2u, 0u, 0u},   // USART2 (APB1)
    {Pin{Port::A, 3u},  Signal::UartRx, 2u, 0u, 0u},
    {Pin{Port::B, 10u}, Signal::UartTx, 3u, 0u, 0u},   // USART3 (APB1)
    {Pin{Port::B, 11u}, Signal::UartRx, 3u, 0u, 0u},
    {Pin{Port::A, 5u},  Signal::SpiSck,  1u, 0u, 0u},  // SPI1
    {Pin{Port::A, 6u},  Signal::SpiMiso, 1u, 0u, 0u},
    {Pin{Port::A, 7u},  Signal::SpiMosi, 1u, 0u, 0u},
    {Pin{Port::A, 4u},  Signal::SpiCs,   1u, 0u, 0u},
    {Pin{Port::B, 13u}, Signal::SpiSck,  2u, 0u, 0u},  // SPI2
    {Pin{Port::B, 14u}, Signal::SpiMiso, 2u, 0u, 0u},
    {Pin{Port::B, 15u}, Signal::SpiMosi, 2u, 0u, 0u},
    {Pin{Port::B, 12u}, Signal::SpiCs,   2u, 0u, 0u},
    {Pin{Port::B, 6u},  Signal::I2cScl,  1u, 0u, 0u},  // I2C1
    {Pin{Port::B, 7u},  Signal::I2cSda,  1u, 0u, 0u},
    {Pin{Port::A, 0u},  Signal::Pwm,     2u, 0u, 1u},  // PWM TIM2_CH1
    {Pin{Port::A, 1u},  Signal::Adc,     1u, 0u, 1u},  // ADC1 IN1
    {Pin{Port::B, 0u},  Signal::Adc,     1u, 0u, 8u},  // ADC1 IN8
    {Pin{Port::C, 13u}, Signal::Led,     0u, 0u, 0u},  // LED
}};

static_assert(kPins.valid(), "f103_generic: конфликт или незаданный пин в карте");

} // namespace board
