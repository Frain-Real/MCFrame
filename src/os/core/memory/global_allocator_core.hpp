// global_allocator_core.hpp
// ---------------------------------------------------------------------------
// Логика глобального аллокатора без подмены символов: выделение, освобождение,
// usable_size и realloc над кучей MCFrame. Вынесена из global_allocator.cpp,
// чтобы регресс-тест мог вызывать ту же логику, не переопределяя malloc/new:
// на mock-сборке ASan вызывает malloc до main(), когда куча ещё не готова.
// ---------------------------------------------------------------------------
#pragma once
#include "memory_manager.hpp"
#include <cstdint>

namespace embed::global_allocator {

inline Size usable_size(void* ptr) noexcept {
    return g_memory_manager.heap_usable_size(ptr);
}

inline void* allocate(Size size) noexcept {
    if (size == 0u) size = 1u;
    return g_memory_manager.heap_alloc(size);
}

inline void deallocate(void* ptr) noexcept {
    g_memory_manager.heap_free(ptr);
}

inline void* reallocate(void* ptr, Size size) noexcept {
    if (ptr == nullptr) return allocate(size);
    if (size == 0u) {
        deallocate(ptr);
        return nullptr;
    }

    const Size old_size = usable_size(ptr);

    // Сжатие и совпадение делаем на месте: блок отдаётся целиком,
    // поэтому уменьшение размера безопасно.
    if (old_size >= size) return ptr;

    void* np = allocate(size);
    if (np == nullptr) return nullptr;      // старый блок НЕ трогаем

    auto*       dst = static_cast<uint8_t*>(np);
    const auto* src = static_cast<const uint8_t*>(ptr);
    for (Size i = 0u; i < old_size; ++i) dst[i] = src[i];

    deallocate(ptr);
    return np;
}

} // namespace embed::global_allocator
