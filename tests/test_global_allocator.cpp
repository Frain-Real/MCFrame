// tests/test_global_allocator.cpp
// ---------------------------------------------------------------------------
// Проверка перехвата глобального аллокатора (MCFRAME_OVERRIDE_GLOBAL_ALLOCATOR).
// Собирается только при включённой опции: malloc/calloc/new обязаны уходить
// в кучу MCFrame, а free/delete — возвращать память обратно.
// realloc намеренно не проверяется: известный дефект заголовка блока описан
// в аудите и не входит в задачу покрытия опций.
// ---------------------------------------------------------------------------
#include "os/core/memory/memory_manager.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

using namespace embed;

namespace {

int g_total = 0;
int g_failed = 0;
void check(const char* what, bool ok) {
    ++g_total;
    if (!ok) ++g_failed;
    std::printf("  [%s] %s\n", ok ? "OK  " : "FAIL", what);
}

bool all_zero(const void* p, embed::Size n) {
    const auto* b = static_cast<const uint8_t*>(p);
    for (embed::Size i = 0u; i < n; ++i) {
        if (b[i] != 0u) return false;
    }
    return true;
}

// Компилятор считает стандартные malloc/calloc/operator new «чистыми»
// аллокаторами и может переиспользовать ранее прочитанный heap_free_bytes()
// до вызова. Обращение через volatile-указатель на функцию заставляет
// перечитать счётчик после реального вызова.
using alloc_fn = void* (*)(std::size_t);

} // namespace

int main() {
    std::printf("=== global allocator override ===\n");
    check("memory init", g_memory_manager.init(4096u, 512u) == Status::Ok);
    const Size baseline = g_memory_manager.heap_free_bytes();

    alloc_fn volatile malloc_fn = &std::malloc;
    void* p = malloc_fn(100u);
    check("malloc uses MCFrame heap", p != nullptr &&
          g_memory_manager.heap_free_bytes() < baseline);
    if (p != nullptr) {
        std::memset(p, 0x5Au, 100u);
        std::free(p);
    }
    check("free returns memory", g_memory_manager.heap_free_bytes() == baseline);

    void* c = std::calloc(16u, 4u);
    check("calloc returns zeroed memory", c != nullptr &&
          all_zero(c, 64u) && g_memory_manager.heap_free_bytes() < baseline);
    std::free(c);
    check("calloc free returns memory", g_memory_manager.heap_free_bytes() == baseline);

    alloc_fn volatile new_fn = &::operator new;
    int* q = new (new_fn(sizeof(int))) int(7);
    check("operator new uses MCFrame heap", q != nullptr && *q == 7 &&
          g_memory_manager.heap_free_bytes() < baseline);
    delete q;
    check("operator delete returns memory", g_memory_manager.heap_free_bytes() == baseline);

    void* n = ::operator new(64u, std::nothrow);
    check("nothrow new", n != nullptr);
    ::operator delete(n, std::nothrow);

    void* a = std::aligned_alloc(8u, 32u);
    check("aligned_alloc", a != nullptr && (reinterpret_cast<uintptr_t>(a) % 8u) == 0u);
    std::free(a);

    void* m = nullptr;
    const int rc = posix_memalign(&m, 8u, 32u);
    check("posix_memalign", rc == 0 && m != nullptr);
    std::free(m);

    check("heap intact", g_memory_manager.heap_check());
    check("all memory returned", g_memory_manager.heap_free_bytes() == baseline);

    std::printf("%d/%d проверок пройдено%s\n", g_total - g_failed, g_total,
                g_failed == 0 ? " — все тесты пройдены" : " — ЕСТЬ ОШИБКИ");
    return g_failed == 0 ? 0 : 1;
}
