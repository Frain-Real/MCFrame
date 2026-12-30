#pragma once
#include "../../common.hpp"
#include "../task/task.hpp"
#include <cstdint>
#include <cstddef>
#include <type_traits>

namespace embed {

    #ifndef MCFRAME_MAX_TASKS
    #define MCFRAME_MAX_TASKS 8u
    #endif

    static constexpr uint32_t kMaxTrackedTasks = MCFRAME_MAX_TASKS;

    static_assert(kMaxTrackedTasks >= 1u, "нужна хотя бы одна задача");
    static_assert(kMaxTrackedTasks <= kMaxTasks,
                  "MCFRAME_MAX_TASKS не может превышать kMaxTasks планировщика");

    class memory_manager {
    public:
        // size ВСЕГДА содержит реальный размер блока (включая заголовок);
        // признак «свободен» — флаг kFreeBit.
        static constexpr Size kFreeBit = static_cast<Size>(1) << (sizeof(Size) * 8u - 1u);

        struct heap_block {
            Size        size;
            Size        magic;    // kHeapMagic — детекция порчи/двойного free
            heap_block* next;    // только для свободных блоков (в порядке адресов)

            bool is_free() const noexcept { return (size & kFreeBit) != 0u; }
            Size real_size() const noexcept { return size & ~kFreeBit; }
            void set_size(Size n, bool free) noexcept {
                size = (n & ~kFreeBit) | (free ? kFreeBit : 0u);
            }
        };

        static constexpr Size kHeapMagic    = 0x48454150u;   // 'HEAP'
        /// Выравнивание покрывает max_align_t (на 64-битном хосте 16).
        static constexpr Size kHeapAlign =
            (alignof(std::max_align_t) < 8u) ? 8u
                                             : static_cast<Size>(alignof(std::max_align_t));
        /// Смещение данных от начала блока: заголовок, дополненный до kHeapAlign.
        /// ЕДИНОЕ место для heap_alloc()/heap_free() и глобального аллокатора.
        static constexpr Size kHeapHeader =
            (sizeof(heap_block) + kHeapAlign - 1u) & ~(kHeapAlign - 1u);
        static_assert(kHeapHeader >= sizeof(heap_block),
                      "смещение данных меньше заголовка блока");
        static_assert((kHeapHeader % kHeapAlign) == 0u,
                      "смещение данных должно сохранять выравнивание");
        static constexpr Size kHeapMinBlock = kHeapHeader;

        struct task_slot {
            TaskHandler task       = nullptr;
            uint32_t*   stack_base = nullptr;
            Size        stack_words = 0u;
            Size        high_water  = 0u;       // минимум свободных слов за всё время
        };

    private:
        uint8_t*    heap_start_     = nullptr;
        Size        heap_size_      = 0;
        heap_block* heap_first_     = nullptr;   // первый блок (по адресу)
        /// Свободные блоки строго в порядке адресов: на этом держится слияние НАЗАД
        /// в heap_coalesce() и проверка целостности heap_check().
        heap_block* heap_free_list_ = nullptr;
        Size        heap_free_      = 0;         // ВЕДЁТСЯ, а не вычисляется обходом
        Size        heap_faults_    = 0;         // испорченные / двойные free
        bool        initialized_    = false;

        uint32_t*   stack_pool_base_ = nullptr;
        Size        stack_pool_size_ = 0;   // всего слов
        /// Вершина пула: сколько слов занято от начала; уменьшать можно только для
        /// последнего (верхнего) региона.
        Size        stack_pool_used_ = 0;

        task_slot   slots_[kMaxTrackedTasks]{};

        uint32_t*   ext_ram_base_   = nullptr;
        Size        ext_ram_size_   = 0;   // слов
        bool        ext_ram_active_ = false;
        Size        ext_rom_size_   = 0;   // байт
        bool        ext_rom_active_ = false;

#if MCFRAME_TEST_HOOKS
        // Хук для тестов: вызывается под Lock из операций с кучей/пулом стеков,
        // чтобы проверить, что критическая секция действительно взята.
        void (*heap_hook_)(void*) = nullptr;
        void* heap_hook_ctx_       = nullptr;
#endif

        task_slot* find_slot(TaskHandler t) noexcept;
        task_slot* find_slot_by_stack(uint32_t* base) noexcept;
        task_slot* find_free_slot() noexcept;
        /// Лежит ли участок внутри пула стеков (отличает регион пула от статического массива).
        bool       is_pool_region(const uint32_t* base, Size words) const noexcept;
        void       heap_coalesce(heap_block* b) noexcept;

        static Size align_up(Size n, Size align) noexcept {
            return (n + align - 1u) & ~(align - 1u);
        }

    public:
        memory_manager() noexcept = default;
        memory_manager(const memory_manager&)            = delete;
        memory_manager& operator=(const memory_manager&) = delete;

        // Платформа даёт максимумы и адреса, приложение — сколько использовать;
        // значения обрезаются. heap_bytes == 0 или capacity == 0 => куча не поднимается.
        Status init(Size heap_bytes, Size stack_pool_words,
                    Size ext_ram_words = 0, Size ext_rom_bytes = 0) noexcept;
        bool   is_initialized() const noexcept { return initialized_; }

#if MCFRAME_TEST_HOOKS
        void set_heap_hook(void (*hook)(void*), void* ctx = nullptr) noexcept {
            heap_hook_ = hook;
            heap_hook_ctx_ = ctx;
        }
#endif

        // Пул стеков — СТЕК (LIFO): регионы выдаются от вершины и возвращаются
        // только с вершины; освобождение «из середины» отклоняется (NotSupported).
        uint32_t* stack_alloc(Size words) noexcept;
        /// Вернуть регион пула: Ok — вершина, NotSupported — не вершина, Busy — закреплён
        /// за задачей, NotFound — не из пула/уже возвращён, InvalidArg — nullptr,
        /// Unavailable — пул не сконфигурирован.
        Status stack_free(uint32_t* stack) noexcept;

        /// Зарегистрировать задачу, покрасить стек и собрать стартовый фрейм; SP либо
        /// nullptr. Стек из stack_alloc() привязывается по базе.
        uint32_t* task_stack_init(TaskHandler t, uint32_t* stack, Size words) noexcept;
        /// Снять задачу с учёта (из scheduler::remove_task); регион пула остаётся.
        void task_unregister(TaskHandler t) noexcept;

        void* heap_alloc(Size bytes) noexcept;
        void  heap_free(void* ptr) noexcept;
        bool  heap_available() const noexcept { return heap_size_ != 0u; }

        Size task_stack_free(TaskHandler t) noexcept;   // свободных слов
        Size task_stack_high_water(TaskHandler t) noexcept;
        bool task_stack_overflow(TaskHandler t) noexcept;
        void task_update_high_water(TaskHandler t) noexcept;
        void update_all_high_water() noexcept;
        /// Сбросить водяной знак в «стек свободен» (замер пика на участке кода).
        void task_reset_high_water(TaskHandler t) noexcept;
        void reset_all_high_water() noexcept;

        /// Полная проверка целостности кучи (для тестов и watchdog).
        bool heap_check() const noexcept;

        bool ext_rom_active() const noexcept { return ext_rom_active_; }
        bool ext_rom_read(uint32_t offset, uint8_t* buf, uint32_t len) noexcept;
        bool ext_rom_write(uint32_t offset, const uint8_t* buf, uint32_t len) noexcept;
        bool ext_rom_erase(uint32_t offset, uint32_t len) noexcept;

        Size heap_total()       const noexcept { return heap_size_; }
        Size heap_free_bytes()  const noexcept { return heap_free_; }  // O(1)
        Size heap_used()        const noexcept { return heap_size_ - heap_free_; }
        Size heap_faults()      const noexcept { return heap_faults_; }
        Size heap_largest_free() const noexcept;
        /// Сколько байт доступно пользователю в блоке; 0 — nullptr/чужой/порченый/
        /// уже освобождённый.
        Size heap_usable_size(const void* ptr) const noexcept;

        Size stack_pool_total() const noexcept { return stack_pool_size_; }
        Size stack_pool_used()  const noexcept { return stack_pool_used_; }
        Size stack_pool_free()  const noexcept { return stack_pool_size_ - stack_pool_used_; }

        Size ext_ram_total()    const noexcept { return ext_ram_size_; }
        bool ext_ram_active()   const noexcept { return ext_ram_active_; }
        Size ext_rom_total()    const noexcept { return ext_rom_size_; }
        Size tracked_count()    const noexcept;
        static constexpr Size tracked_capacity() noexcept { return kMaxTrackedTasks; }
        static constexpr Size slot_size() noexcept { return sizeof(task_slot); }

        static constexpr Size static_bytes() noexcept { return sizeof(memory_manager); }
    };

    inline memory_manager g_memory_manager{};
}
