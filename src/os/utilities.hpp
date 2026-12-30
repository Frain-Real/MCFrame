#pragma once

#include "common.hpp"
#include <cstddef>
#include <type_traits>

namespace embed {
namespace utilities {

inline void* memcpy_(void* dst, const void* src, std::size_t len) noexcept {
    return __builtin_memcpy(dst, src, len);
}

inline void* memmove_(void* dst, const void* src, std::size_t len) noexcept {
    return __builtin_memmove(dst, src, len);
}

inline void* memset_(void* dst, int value, std::size_t len) noexcept {
    return __builtin_memset(dst, value, len);
}

template <typename T>
inline int compare_(const T& a, const T& b) noexcept {
    return __builtin_memcmp(&a, &b, sizeof(T));
}

inline void* fast_memcpy(void* dst, const void* src, std::size_t len) noexcept {
    return memcpy_(dst, src, len);
}
inline void* fast_memmove(void* dst, const void* src, std::size_t len) noexcept {
    return memmove_(dst, src, len);
}
inline void* fast_memset(void* dst, uint8_t value, std::size_t len) noexcept {
    return memset_(dst, static_cast<int>(value), len);
}

/// Обнуление, устойчивое к оптимизации (затирание ключей).
inline void secure_zero(void* dst, std::size_t len) noexcept {
    volatile uint8_t* p = static_cast<volatile uint8_t*>(dst);
    for (std::size_t i = 0; i < len; ++i) p[i] = 0u;
}

template <typename T>
inline void copy(T& dst, const T& src) noexcept {
    static_assert(std::is_trivially_copyable_v<T>,
                  "embed::utilities::copy: Type must be trivially copyable");
    memcpy_(&dst, &src, sizeof(T));
}

template <typename T>
inline void fill(T& obj, uint8_t value) noexcept {
    static_assert(std::is_trivially_copyable_v<T>,
                  "embed::utilities::fill: Type must be trivially copyable");
    memset_(&obj, static_cast<int>(value), sizeof(T));
}

template <typename T>
inline void zero(T& obj) noexcept {
    fill(obj, 0u);
}

/// Копирование массива; несоответствие размеров — ошибка компиляции.
template <typename T, std::size_t DstSize, std::size_t SrcSize>
inline Status copy_checked(T (&dst)[DstSize], const T (&src)[SrcSize]) noexcept {
    static_assert(std::is_trivially_copyable_v<T>,
                  "embed::utilities::copy_checked: Type must be trivially copyable");
    static_assert(SrcSize <= DstSize,
                  "embed::utilities::copy_checked: источник больше приёмника");
    memcpy_(dst, src, SrcSize * sizeof(T));
    return Status::Ok;
}

template <typename T>
inline Status copy_buffer(T* dst, std::size_t dst_cap,
                          const T* src, std::size_t src_len) noexcept {
    static_assert(std::is_trivially_copyable_v<T>,
                  "embed::utilities::copy_buffer: Type must be trivially copyable");
    if (dst == nullptr || src == nullptr) return Status::InvalidArg;
    if (src_len > dst_cap) return Status::NoMemory;
    if (src_len == 0u) return Status::Ok;
    memcpy_(dst, src, src_len * sizeof(T));
    return Status::Ok;
}

struct os_rand_ctx_t {
    uint32_t state;
};

/// seed 0 заменяется на 1: xorshift не терпит нулевое состояние.
inline bool os_rand_init(os_rand_ctx_t* ctx, uint32_t seed) noexcept {
    if (ctx == nullptr) return false;
    ctx->state = (seed == 0u) ? 1u : seed;
    return true;
}

inline uint32_t os_rand(os_rand_ctx_t* ctx) noexcept {
    if (ctx == nullptr) return 0u;
    uint32_t x = ctx->state;
    x ^= x << 13u;
    x ^= x >> 17u;
    x ^= x << 5u;
    ctx->state = x;
    return x;
}

/// [min, max] включительно; rejection sampling без modulo bias.
inline uint32_t os_rand_range(os_rand_ctx_t* ctx, uint32_t min, uint32_t max) noexcept {
    if (ctx == nullptr) return min;
    if (min >= max) return min;

    // min==0, max==UINT32_MAX: range==0 и UINT32_MAX % range — деление на ноль.
    if (min == 0u && max == 0xFFFFFFFFu) return os_rand(ctx);

    const uint32_t range = max - min + 1u;
    const uint32_t limit = 0xFFFFFFFFu - (0xFFFFFFFFu % range);

    uint32_t r;
    do {
        r = os_rand(ctx);
    } while (r >= limit);

    return min + (r % range);
}

} // namespace utilities
} // namespace embed
