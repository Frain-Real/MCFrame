// Общие объявления generic-платы STM32F407/STM32G431 (M4F).
//
// Пины берутся из карты конкретной платы (kPins), а вся логика драйверов
// (UART/I2C/SPI/ADC/PWM/EXTI/NVS) одинакова — различия F4/G4 остались только
// в карте пинов (каналы ADC) и в хранилище NVS, которое задаёт board.cpp.
// Подключать после pins.hpp платы: заголовок ссылается на board::kPins.
#pragma once

#include "boards/pin_map.hpp"

#include "hal/IGpio.hpp"
#include "hal/ISpi.hpp"
#include "hal/IPwm.hpp"
#include "hal/IUart.hpp"
#include "hal/II2c.hpp"
#include "hal/IAdc.hpp"
#include "hal/INvs.hpp"

#include "stm32_periph_m4.hpp"
#include "platforms/stm32/sd_spi.hpp"

namespace board {

using Uart    = embed::hal::IUart;
using I2c     = embed::hal::II2c;
using Adc     = embed::hal::IAdc;
using Console = embed::hal::IUart;
using Spi     = embed::hal::ISpi;
using Pwm     = embed::hal::IPwm;
using Gpio    = embed::hal::IGpioPin;
using Nvs     = embed::hal::INvs;
using Sd      = embed::stm32::sd::Card;

using Pins = PinMap<20>;
constexpr const Pins& pins() noexcept { return kPins; }

Uart& uart1() noexcept;
Uart& uart2() noexcept;
I2c&  i2c1() noexcept;
I2c&  i2c2() noexcept;
Adc&  adc1() noexcept;
Console& console() noexcept;
Gpio& led() noexcept;
Gpio& spi_cs() noexcept;
Spi&  spi1() noexcept;
Spi&  spi2() noexcept;
Pwm&  pwm1() noexcept;
Nvs&  nvs() noexcept;
Sd&   sd() noexcept;

/// Инстанс-шаблоны (board::uart<2>(), board::spi<2>(), board::i2c<1>()):
/// приложение параметризует драйвер номером периферии, а не именем функции.
template <uint8_t I>
inline auto& uart() noexcept {
    if constexpr (I == 1u) return uart1();
    else if constexpr (I == 2u) return uart2();
    else static_assert(I == 1u || I == 2u, "generic STM32F4/G4: нет такого UART");
}

template <uint8_t I>
inline auto& spi() noexcept {
    if constexpr (I == 1u) return spi1();
    else if constexpr (I == 2u) return spi2();
    else static_assert(I == 1u || I == 2u, "generic STM32F4/G4: нет такого SPI");
}

template <uint8_t I>
inline auto& i2c() noexcept {
    if constexpr (I == 1u) return i2c1();
    else if constexpr (I == 2u) return i2c2();
    else static_assert(I == 1u || I == 2u, "generic STM32F4/G4: нет такого I2C");
}

void init() noexcept;
/// Инициализация только периферии (LED/CS/UART/ADC), без NVS: для self-test-образов.
void init_peripherals() noexcept;

} // namespace board
