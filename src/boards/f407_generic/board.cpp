#include "boards/f407_generic/board.hpp"
#include "os/nvs/nvs.hpp"

#ifndef MCFRAME_NVS_SIZE
#define MCFRAME_NVS_SIZE (32u * 1024u)
#endif
#ifndef MCFRAME_NVS_OFFSET
#define MCFRAME_NVS_OFFSET (32u * 1024u)
#endif

namespace board::detail {

// NVS: два 16-КБ сектора сразу за загрузчиком; FlashSectorStorage, а не
// InternalFlashStorage: секторы F4 16/64/128K, «страница» 128K не стирает 16K-банк.
#if MCFRAME_NVS_SIZE > 0
embed::nvs::FlashSectorStorage g_nvs_flash{MCFRAME_NVS_OFFSET, MCFRAME_NVS_SIZE, 16u * 1024u};
#endif

} // namespace board::detail

// Общая с G431 реализация (драйверы, доступы, init, EXTI-обработчики).
#include "boards/common/m4_generic_impl.hpp"
