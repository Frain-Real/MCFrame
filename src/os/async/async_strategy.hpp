#pragma once
#include <cstdint>
#include <type_traits>

namespace embed::async {

enum class Strategy : uint8_t {
    Polling = 0,
    Async,
    Dma,
};

/// Приоритет у strategy(), иначе kStrategy.
template <typename Driver, typename = void>
struct DriverStrategy {
    static Strategy get() noexcept { return Driver::kStrategy; }
};

template <typename Driver>
struct DriverStrategy<Driver, std::void_t<decltype(Driver::strategy())>> {
    static Strategy get() noexcept { return Driver::strategy(); }
};

} // namespace embed::async
