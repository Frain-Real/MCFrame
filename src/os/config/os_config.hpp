#pragma once

// Ёмкости ядра (статическая RAM): переопределяются -DMCFRAME_MAX_CORES / -DMCFRAME_MAX_PRIORITIES.

/// Максимум ядер (compile-time); планировщик берёт фактическое число у platform::ops().core_count().
#ifndef MCFRAME_MAX_CORES
#define MCFRAME_MAX_CORES 1u
#endif

/// Уровней приоритета (0 — высший); меньше уровней — меньше памяти.
#ifndef MCFRAME_MAX_PRIORITIES
#define MCFRAME_MAX_PRIORITIES 8u
#endif

/// Квант round-robin для задач одного приоритета, тиков; 0 — выключено.
#ifndef MCFRAME_TIME_SLICE_TICKS
#define MCFRAME_TIME_SLICE_TICKS 0u
#endif

/// Тестовый хук планировщика (только mock, в прошивку не попадает).
#ifndef MCFRAME_TEST_HOOKS
#define MCFRAME_TEST_HOOKS 0
#endif

/// Минимальный размер стека задачи в словах: стартовый фрейм пишется ниже
/// вершины, поэтому слишком маленький стек затирал бы память до его начала.
/// ARMv7-M: 16 слов базового фрейма (8 исключение + 8 R4-R11), 50 слов с FPU
/// (16 + 18 S0-S15/FPSCR + 16 S16-S31). Mock трактует фрейм как 4 слова.
#ifndef MCFRAME_MIN_STACK_WORDS
  #if defined(MCFRAME_ARCH_FPU) && (MCFRAME_ARCH_FPU != 0)
    #define MCFRAME_MIN_STACK_WORDS 50u
  #else
    #define MCFRAME_MIN_STACK_WORDS 16u
  #endif
#endif

namespace embed::config {

    inline constexpr unsigned kMaxCores = MCFRAME_MAX_CORES;

    inline constexpr unsigned kMaxPriority = MCFRAME_MAX_PRIORITIES;

    inline constexpr uint32_t kTimeSliceTicks = MCFRAME_TIME_SLICE_TICKS;

    inline constexpr uint32_t kMinStackWords = MCFRAME_MIN_STACK_WORDS;

    static_assert(kMaxCores >= 1u, "MCFRAME_MAX_CORES должен быть >= 1");
    static_assert(kMaxCores <= 16u, "MCFRAME_MAX_CORES разумно ограничить 16");
    static_assert(kMaxPriority >= 2u, "нужно минимум 2 уровня приоритета");
    static_assert(kMaxPriority <= 32u, "маска приоритетов 32-битная");

} // namespace embed::config
