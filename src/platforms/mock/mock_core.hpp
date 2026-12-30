// platforms/mock/mock_core.hpp
#pragma once
// ---------------------------------------------------------------------------
// Управление платформенной моделью ядер в mock-сборке.
//
// Планировщик узнаёт число ядер только через platform::ops().core_count().
// На реальном MCU это константа платформы, а host-тесты должны уметь
// проверить ветки MCFRAME_MAX_CORES > 1. Хук доступен лишь при
// MCFRAME_TEST_HOOKS=1 (его включает cmake/toolchain-mock.cmake), поэтому
// в обычной прошивке переключателя нет.
// ---------------------------------------------------------------------------
#include "../../os/config/os_config.hpp"

#include <cstdint>

namespace embed::mock_platform {

#if MCFRAME_TEST_HOOKS
/// Задать число ядер, которое вернёт platform::ops().core_count().
/// 0 трактуется как 1; ограничение MCFRAME_MAX_CORES применяет планировщик.
void set_core_count(uint32_t cores) noexcept;
uint32_t core_count() noexcept;
#endif

} // namespace embed::mock_platform
