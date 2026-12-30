// platforms/mock/platform_critical_mock.hpp
#pragma once

#include <cstdint>

namespace embed::mock_platform {

/// Текущая глубина mock-критической секции (для проверки в хостовых тестах).
uint32_t critical_depth() noexcept;

} // namespace embed::mock_platform
