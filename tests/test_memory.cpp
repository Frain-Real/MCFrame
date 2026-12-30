// tests/test_memory.cpp
// ---------------------------------------------------------------------------
// Регресс B2: глобальный аллокатор и memory_manager обязаны использовать одно
// смещение заголовка блока (kHeapHeader). Прежде header_of() вычитал
// sizeof(heap_block): 12 байт на 32-бит против отступа 16 и 24 байта на
// 64-бит против отступа 16. usable_size/realloc читали не тот заголовок.
//
// Логика аллокатора проверяется через global_allocator_core.hpp (её же
// вызывают malloc/free/realloc из global_allocator.cpp): подменить malloc
// глобально в тесте нельзя — ASan вызывает его до main(), когда куча ещё
// не инициализирована.
// ---------------------------------------------------------------------------
#include "os/core/memory/global_allocator_core.hpp"
#include "os/core/memory/memory_manager.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

int g_failed = 0;
int g_total  = 0;

void check(const char* what, bool ok) {
    ++g_total;
    if (!ok) ++g_failed;
    (void)std::printf("  [%s] %s\n", ok ? "OK  " : "FAIL", what);
}

bool is_aligned(const void* ptr, embed::Size align) {
    return (reinterpret_cast<uintptr_t>(ptr) % align) == 0u;
}

} // namespace

int main() {
    using embed::Size;
    using embed::g_memory_manager;
    using embed::memory_manager;
    namespace ga = embed::global_allocator;

    constexpr Size kTestHeapBytes = 8u * 1024u;
    const Size align = memory_manager::kHeapAlign;

    if (g_memory_manager.init(kTestHeapBytes, 0u) != embed::Status::Ok) {
        (void)std::fputs("memory: init failed\n", stderr);
        return 1;
    }

    (void)std::printf("memory allocator:\n");
    const Size before = g_memory_manager.heap_free_bytes();

    check("kHeapMinBlock == kHeapHeader",
          memory_manager::kHeapMinBlock == memory_manager::kHeapHeader);
    check("kHeapHeader >= sizeof(heap_block)",
          memory_manager::kHeapHeader >= sizeof(memory_manager::heap_block));
    check("kHeapHeader кратен kHeapAlign",
          (memory_manager::kHeapHeader % align) == 0u);

    // ── Прямой heap_alloc: usable_size и выравнивание ──
    void* raw = g_memory_manager.heap_alloc(17u);
    check("heap_alloc(17) != nullptr", raw != nullptr);
    if (raw != nullptr) {
        check("heap_alloc: указатель выровнен", is_aligned(raw, align));
        check("heap_usable_size(heap_alloc(17)) >= 17",
              g_memory_manager.heap_usable_size(raw) >= 17u);
        g_memory_manager.heap_free(raw);
    }

    // ── allocate: usable_size обязан покрывать запрос ──
    void* p = ga::allocate(32u);
    check("allocate(32) != nullptr", p != nullptr);
    if (p == nullptr) return 1;

    check("allocate(32): указатель выровнен", is_aligned(p, align));
    const Size usable = ga::usable_size(p);
    check("usable_size(allocate(32)) >= 32", usable >= 32u);
    check("global_allocator::usable_size == memory_manager::heap_usable_size",
          usable == g_memory_manager.heap_usable_size(p));

    // Заполняем ВСЕ доступные байты: если usable_size завышен, проверка
    // упадёт на heap_check()/ASan. Первые 32 байта нужны для realloc.
    (void)std::memset(p, 0xA5, usable);

    // ── realloc: рост на размер больше старого usable_size ──
    // На 32-бит прежний код читал magic как size (огромное значение) и
    // возвращал старый указатель, хотя блок был мал; на 64-бит терял данные.
    void* grown = ga::reallocate(p, 1024u);
    check("realloc(32 -> 1024) != nullptr", grown != nullptr);
    if (grown == nullptr) {
        ga::deallocate(p);
        return 1;
    }

    check("realloc: указатель выровнен", is_aligned(grown, align));
    check("realloc: usable_size >= 1024", ga::usable_size(grown) >= 1024u);
    const auto* bytes = static_cast<const unsigned char*>(grown);
    bool preserved = true;
    for (Size i = 0; i < 32u; ++i) {
        if (bytes[i] != 0xA5u) preserved = false;
    }
    check("realloc: первые 32 байта сохранены", preserved);

    // ── realloc: сжатие не должно терять данные ──
    (void)std::memset(grown, 0x5A, 1024u);
    void* shrunk = ga::reallocate(grown, 16u);
    check("realloc(1024 -> 16) != nullptr", shrunk != nullptr);
    if (shrunk != nullptr) {
        check("realloc: сжатый указатель выровнен", is_aligned(shrunk, align));
        check("realloc: сжатый usable_size >= 16", ga::usable_size(shrunk) >= 16u);
        bool shrunk_data_ok = true;
        const auto* small = static_cast<const unsigned char*>(shrunk);
        for (Size i = 0; i < 16u; ++i) {
            if (small[i] != 0x5Au) shrunk_data_ok = false;
        }
        check("realloc: первые 16 байт сохранены", shrunk_data_ok);
        ga::deallocate(shrunk);
    } else {
        ga::deallocate(grown);
    }

    check("после allocate/realloc/deallocate статистика восстановлена",
          g_memory_manager.heap_free_bytes() == before);
    check("heap_check() после allocate/realloc/deallocate",
          g_memory_manager.heap_check());

    // ── realloc(nullptr, n) == allocate(n); realloc(p, 0) освобождает ──
    void* from_null = ga::reallocate(nullptr, 24u);
    check("realloc(nullptr, 24) == allocate(24)",
          from_null != nullptr && ga::usable_size(from_null) >= 24u);
    void* zero_size = ga::reallocate(from_null, 0u);
    check("realloc(p, 0) -> nullptr и освобождает",
          zero_size == nullptr && g_memory_manager.heap_free_bytes() == before);

    // ── Серия allocate/deallocate разных размеров ──
    const Size sizes[] = {1u, 7u, 8u, 15u, 16u, 17u, 31u, 32u, 33u, 63u, 64u};
    bool all_ok = true;
    for (Size n : sizes) {
        void* q = ga::allocate(n);
        if (q == nullptr || !is_aligned(q, align) || ga::usable_size(q) < n) {
            all_ok = false;
        } else {
            (void)std::memset(q, 0x3C, n);
        }
        ga::deallocate(q);
    }
    check("allocate 1..64: выровнен и usable_size >= запроса", all_ok);
    check("heap_check() после серии allocate/deallocate",
          g_memory_manager.heap_check());
    check("статистика восстановлена после серии allocate/deallocate",
          g_memory_manager.heap_free_bytes() == before);

    (void)std::printf("%d/%d проверок пройдено%s\n",
                      g_total - g_failed, g_total,
                      g_failed == 0 ? " — все тесты пройдены" : "");
    return g_failed == 0 ? 0 : 1;
}
