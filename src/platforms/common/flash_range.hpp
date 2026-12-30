// platforms/common/flash_range.hpp
// ---------------------------------------------------------------------------
// Общий для F1 и F4/G4 range-check встроенной Flash: попадает ли диапазон
// [addr, addr+len) в [base, base+capacity). Проверка без переполнения суммы:
// адреса и длины — 32-битные, сравниваем вычитанием, а не addr+len.
// ---------------------------------------------------------------------------
#pragma once

#include <cstdint>

namespace embed::platform::detail {

/// true, если [addr, addr+len) целиком внутри [base, base+capacity).
inline constexpr bool flash_range_contains(uint32_t addr, uint32_t len,
                                           uint32_t base,
                                           uint32_t capacity) noexcept {
    if (addr < base) return false;
    const uint32_t off = addr - base;
    return off <= capacity && len <= capacity - off;
}

} // namespace embed::platform::detail
