// Глобальная подмена malloc/calloc/realloc/free/operator new кучей MCFrame;
// включается только при -DMCFRAME_OVERRIDE_GLOBAL_ALLOCATOR=ON (на mock libstdc++
// тоже ходит сюда — неинициализированная куча даёт std::terminate).
#include "memory_manager.hpp"
#include "global_allocator_core.hpp"

#include <cstddef>
#include <cstdint>
#include <new>

namespace {

using embed::Size;

/// Не через utilities::fill(): fill(ptr, 0) выводит T = void и зануляет один байт.
inline void zero_bytes(void* dst, Size n) noexcept {
    volatile uint8_t* p = static_cast<volatile uint8_t*>(dst);
    for (Size i = 0; i < n; ++i) p[i] = 0u;
}

} // namespace

namespace global_allocator = embed::global_allocator;

extern "C" {

void* malloc(std::size_t size) noexcept {
    return global_allocator::allocate(static_cast<Size>(size));
}

void free(void* ptr) noexcept {
    global_allocator::deallocate(ptr);
}

void* calloc(std::size_t count, std::size_t size) noexcept {
    if (count == 0u || size == 0u) return nullptr;
    if (count > (static_cast<std::size_t>(-1) / size)) return nullptr;  // overflow

    const std::size_t total = count * size;
    void* p = global_allocator::allocate(static_cast<Size>(total));
    if (p != nullptr) zero_bytes(p, static_cast<Size>(total));   // ВЕСЬ блок
    return p;
}

void* realloc(void* ptr, std::size_t size) noexcept {
    return global_allocator::reallocate(ptr, static_cast<Size>(size));
}

void* aligned_alloc(std::size_t alignment, std::size_t size) noexcept {
    // Куча выровнена по kHeapAlign, поэтому более строгое выравнивание отклоняем.
    if (alignment > embed::memory_manager::kHeapAlign) return nullptr;
    return malloc(size);
}

int posix_memalign(void** memptr, std::size_t alignment, std::size_t size) noexcept {
    if (memptr == nullptr) return 22;       // EINVAL
    void* p = aligned_alloc(alignment, size);
    if (p == nullptr) return 12;            // ENOMEM
    *memptr = p;
    return 0;
}

/// _sbrk для newlib: отдаём nullptr, чтобы не было двух независимых куч.
void* _sbrk(std::ptrdiff_t /*incr*/) noexcept {
    return nullptr;
}

} // extern "C"

// При -fno-exceptions бросать bad_alloc нельзя (std::terminate): возвращаем nullptr.

void* operator new(std::size_t size) {
    return malloc(size);
}
void* operator new[](std::size_t size) {
    return malloc(size);
}
void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    return malloc(size);
}
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
    return malloc(size);
}

void operator delete(void* ptr) noexcept { free(ptr); }
void operator delete[](void* ptr) noexcept { free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { free(ptr); }
void operator delete(void* ptr, const std::nothrow_t&) noexcept { free(ptr); }
void operator delete[](void* ptr, const std::nothrow_t&) noexcept { free(ptr); }
