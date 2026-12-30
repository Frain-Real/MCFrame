// Регресс B2: глобальный аллокатор и memory_manager используют одно смещение заголовка (kHeapHeader).
// Логика проверяется через global_allocator_core.hpp: подменить malloc глобально нельзя (ASan).
#include "os/core/memory/global_allocator_core.hpp"
#include "os/core/memory/memory_manager.hpp"
#include "os/core/task/task.hpp"
#include "arch/armv7m/frame.hpp"
#include "os/config/os_config.hpp"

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

void stack_entry(void*) noexcept {}

// Строит реальный ARMv7-M стартовый кадр ровно в буфере words и проверяет,
// что слово-страж stack[0] не тронуто, SP ниже вершины и выровнен по 8 байтам,
// а за вершину буфера ничего не записано.
bool arm_frame_keeps_guard(bool fpu, embed::Size words) {
    if (words > 64u) return false;
    alignas(8) uint32_t storage[64]{};
    storage[0] = embed::kStackGuardMagic;
    for (embed::Size i = 1u; i < words; ++i) storage[i] = 0xA5A5A5A5u;
    uint32_t* sp = embed::arch::armv7m::build_task_frame(
        storage + words, &stack_entry, nullptr, fpu);
    if (sp == nullptr || sp < storage + 1 || sp > storage + words) return false;
    if ((reinterpret_cast<uintptr_t>(sp) % 8u) != 0u) return false;
    if (storage[0] != embed::kStackGuardMagic) return false;
    for (embed::Size i = words; i < 64u; ++i) {
        if (storage[i] != 0u) return false;
    }
    return true;
}

}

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

    // Прямой heap_alloc: usable_size и выравнивание.
    void* raw = g_memory_manager.heap_alloc(17u);
    check("heap_alloc(17) != nullptr", raw != nullptr);
    if (raw != nullptr) {
        check("heap_alloc: указатель выровнен", is_aligned(raw, align));
        check("heap_usable_size(heap_alloc(17)) >= 17",
              g_memory_manager.heap_usable_size(raw) >= 17u);
        g_memory_manager.heap_free(raw);
    }

    void* p = ga::allocate(32u);
    check("allocate(32) != nullptr", p != nullptr);
    if (p == nullptr) return 1;

    check("allocate(32): указатель выровнен", is_aligned(p, align));
    const Size usable = ga::usable_size(p);
    check("usable_size(allocate(32)) >= 32", usable >= 32u);
    check("global_allocator::usable_size == memory_manager::heap_usable_size",
          usable == g_memory_manager.heap_usable_size(p));

    // Заполняем все доступные байты: завышенный usable_size упадёт на heap_check()/ASan.
    (void)std::memset(p, 0xA5, usable);

    // На 32-бит прежний код читал magic как size (огромное значение) и возвращал старый указатель.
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

    void* from_null = ga::reallocate(nullptr, 24u);
    check("realloc(nullptr, 24) == allocate(24)",
          from_null != nullptr && ga::usable_size(from_null) >= 24u);
    void* zero_size = ga::reallocate(from_null, 0u);
    check("realloc(p, 0) -> nullptr и освобождает",
          zero_size == nullptr && g_memory_manager.heap_free_bytes() == before);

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

    // Две задачи чередуют new/delete (через глобальный аллокатор) и прямой
    // heap_alloc/heap_free: куча должна оставаться целой.
    {
        void* ta[12]{};
        void* tb[12]{};
        bool alloc_ok = true;
        for (Size i = 0; i < 12u; ++i) {
            // «Задача A» и «задача B» выделяют вперемешку, разными размерами.
            ta[i] = ga::allocate(24u + i * 8u);
            tb[i] = g_memory_manager.heap_alloc(40u + i * 4u);
            if (ta[i] == nullptr || tb[i] == nullptr) alloc_ok = false;
            if (ta[i] != nullptr) (void)std::memset(ta[i], static_cast<int>(0xA0u + i), 16u);
            if (tb[i] != nullptr) (void)std::memset(tb[i], static_cast<int>(0x50u + i), 16u);
        }
        check("две задачи: все блоки выделены", alloc_ok);

        bool data_ok = true;
        for (Size i = 0; i < 12u; ++i) {
            if (ta[i] != nullptr &&
                static_cast<const unsigned char*>(ta[i])[0] != static_cast<unsigned char>(0xA0u + i)) {
                data_ok = false;
            }
            if (tb[i] != nullptr &&
                static_cast<const unsigned char*>(tb[i])[0] != static_cast<unsigned char>(0x50u + i)) {
                data_ok = false;
            }
        }
        check("две задачи: блоки не перекрылись", data_ok);
        check("две задачи: heap_check() до освобождения",
              g_memory_manager.heap_check());

        for (Size i = 0; i < 12u; i += 2u) ga::deallocate(ta[i]);
        for (Size i = 0; i < 12u; i += 2u) g_memory_manager.heap_free(tb[i]);
        for (Size i = 1; i < 12u; i += 2u) g_memory_manager.heap_free(tb[i]);
        for (Size i = 1; i < 12u; i += 2u) ga::deallocate(ta[i]);
        check("две задачи: heap_check() после освобождения",
              g_memory_manager.heap_check());
        check("две задачи: вся память вернулась",
              g_memory_manager.heap_free_bytes() == before);
    }

    // Минимальный стек: стартовый ARM-кадр (16 слов, с FPU 50) + отдельное
    // слово-страж + допуск на выравнивание вершины к 8 байтам.
    (void)std::printf("task stack guard:\n");
    {
        using embed::task;
        using embed::Status;
        using embed::config::kMinStackWords;
#if defined(MCFRAME_ARCH_FPU) && (MCFRAME_ARCH_FPU != 0)
        constexpr Size kArmFrameWords = 50u;
        constexpr bool kArmFpu = true;
#else
        constexpr Size kArmFrameWords = 16u;
        constexpr bool kArmFpu = false;
#endif
        check("kMinStackWords = кадр + страж + выравнивание",
              kMinStackWords == kArmFrameWords + 2u);
        check("ARM-кадр 16 слов сохраняет страж при 18 словах",
              arm_frame_keeps_guard(false, 18u));
        check("ARM-кадр 50 слов (FPU) сохраняет страж при 52 словах",
              arm_frame_keeps_guard(true, 52u));
        check("реальный ARM-кадр ровно в kMinStackWords сохраняет страж",
              arm_frame_keeps_guard(kArmFpu, kMinStackWords));

        static task mint;
        mint.reset();
        check("min task init",
              mint.init(&stack_entry, nullptr, "min", kMinStackWords, 0u) == Status::Ok);
        alignas(8) static uint32_t min_stack[kMinStackWords]{};
        check("task_stack_init(kMinStackWords - 1) -> nullptr",
              g_memory_manager.task_stack_init(&mint, min_stack, kMinStackWords - 1u) == nullptr);
        uint32_t* sp = g_memory_manager.task_stack_init(&mint, min_stack, kMinStackWords);
        check("task_stack_init(kMinStackWords) принят",
              sp != nullptr && sp >= min_stack + 1 && sp <= min_stack + kMinStackWords);
        check("страж на дне минимального стека цел",
              min_stack[0] == embed::kStackGuardMagic &&
              !g_memory_manager.task_stack_overflow(&mint));
        g_memory_manager.task_unregister(&mint);

        // База, выровненная лишь по 4 байтам (как обычный массив uint32_t на ARM):
        // кадр не должен затронуть ни страж, ни слово перед буфером.
        alignas(8) static uint32_t raw_stack[kMinStackWords + 1u]{};
        raw_stack[0] = 0x12345678u;
        uint32_t* base4 = raw_stack + 1u;
        mint.reset();
        check("min task init (4-байтовая база)",
              mint.init(&stack_entry, nullptr, "min4", kMinStackWords, 0u) == Status::Ok);
        uint32_t* sp4 = g_memory_manager.task_stack_init(&mint, base4, kMinStackWords);
        check("4-байтовая база: стек принят, страж и канарейка целы",
              sp4 != nullptr && base4[0] == embed::kStackGuardMagic &&
              raw_stack[0] == 0x12345678u);
        g_memory_manager.task_unregister(&mint);
    }

    (void)std::printf("%d/%d проверок пройдено%s\n",
                      g_total - g_failed, g_total,
                      g_failed == 0 ? " — все тесты пройдены" : "");
    return g_failed == 0 ? 0 : 1;
}
