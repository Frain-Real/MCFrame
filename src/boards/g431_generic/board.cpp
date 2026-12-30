#include "boards/g431_generic/board.hpp"
#include "os/nvs/nvs.hpp"

#ifndef MCFRAME_NVS_SIZE
#define MCFRAME_NVS_SIZE 0u
#endif
#ifndef MCFRAME_NVS_OFFSET
#define MCFRAME_NVS_OFFSET 0u
#endif

namespace board::detail {

// NVS: 4 КБ в конце Flash у flat-образа; для slot-образа 0 (128 КБ заняты
// загрузчиком, слотами и метаданными). Внешнее — через приложение и hal::INvs.
#if MCFRAME_NVS_SIZE > 0
embed::ota::InternalFlashStorage g_nvs_flash{MCFRAME_NVS_OFFSET, MCFRAME_NVS_SIZE};
#endif

} // namespace board::detail

// Общая с F407 реализация (драйверы, доступы, init, EXTI-обработчики).
#include "boards/common/m4_generic_impl.hpp"

namespace {

// USB FS (PA11/PA12) — собственный контроллер G4, у F407 его нет.
embed::stm32g4::usb::UsbFsG4Hal g_usb;

} // namespace

namespace board {

Usb& usb() noexcept { return g_usb; }

} // namespace board
