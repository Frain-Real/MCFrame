#pragma once
// Общий тип стратегии обмена для портов, интерфейсов и драйверов.
#include <cstdint>
#include <type_traits>

namespace embed::async {

/// Стратегия выполнения передачи (выбирается конфигурацией интерфейса).
enum class Strategy : uint8_t {
/// Опрос с уступкой планировщику.
    Polling = 0,
/// Прерывания: HAL сообщает о завершении.
    Async,
/// DMA: ядро только ждёт завершения.
    Dma,
};

/// Стратегия драйвера: приоритет у strategy(), иначе kStrategy.
template <typename Driver, typename = void>
struct DriverStrategy {
    static Strategy get() noexcept { return Driver::kStrategy; }
};

template <typename Driver>
struct DriverStrategy<Driver, std::void_t<decltype(Driver::strategy())>> {
    static Strategy get() noexcept { return Driver::strategy(); }
};

} // namespace embed::async
