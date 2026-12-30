// Generic-плата STM32G431 (общая часть — boards/common/m4_generic_board.hpp).
#pragma once

#include "boards/g431_generic/pins.hpp"
#include "boards/common/m4_generic_board.hpp"

#include "platforms/stm32g4/usb_fs_g4.hpp"

namespace board {

// Всё, что одинаково у F407 и G431 (драйверы, пины, шаблоны, init), объявлено
// в boards/common/m4_generic_board.hpp. Плата добавляет только своё: USB.
using Usb = embed::stm32g4::usb::UsbFsG4Hal;
Usb& usb() noexcept;

} // namespace board
