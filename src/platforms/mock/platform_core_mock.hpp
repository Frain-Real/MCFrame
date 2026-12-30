// Модель ядер mock-платформы для host-тестов планировщика (MCFRAME_TEST_HOOKS).
#pragma once

#include "../../os/config/os_config.hpp"

#include <cstdint>

#if MCFRAME_TEST_HOOKS
namespace embed::mock_platform {

// Сколько ядер mock сообщает планировщику: 1..config::kMaxCores.
void set_core_count(uint32_t cores) noexcept;
uint32_t core_count() noexcept;

// «Исполняющееся» ядро, от имени которого работает планировщик.
void set_current_core(uint32_t core) noexcept;

// Сколько IPI (platform::Ops::send_ipi) доставлено каждому ядру.
uint32_t ipi_count(uint32_t core) noexcept;
void reset_ipi_counters() noexcept;

} // namespace embed::mock_platform
#endif
