#pragma once

// Ёмкости ядра (статическая RAM): переопределяются -DMCFRAME_MAX_PRIORITIES.

/// Максимум ядер (compile-time). SMP не поддерживается: планировщик, таймер и
/// heap защищены только локальной критической секцией (PRIMASK), межъядерных
/// блокировок и барьеров памяти нет, поэтому допустимо ровно одно ядро.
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

/// Минимальный размер стека задачи в словах, включая отдельное слово-страж
/// stack[0] и слово-допуск на выравнивание вершины к 8 байтам (build_task_frame
/// округляет SP вниз, поэтому при базе, выровненной лишь по 4 байтам, кадр
/// может потребовать лишнее слово). ARMv7-M: 16 слов базового фрейма
/// (8 исключение + 8 R4-R11) + 2 = 18; с FPU: 50 слов (16 + 18 S0-S15/FPSCR +
/// 16 S16-S31) + 2 = 52. Mock трактует фрейм как 4 слова, но нижняя граница
/// конфигурации общая: меньшее значение не гарантирует сохранность стража.
#ifndef MCFRAME_MIN_STACK_WORDS
  #if defined(MCFRAME_ARCH_FPU) && (MCFRAME_ARCH_FPU != 0)
    #define MCFRAME_MIN_STACK_WORDS 52u
  #else
    #define MCFRAME_MIN_STACK_WORDS 18u
  #endif
#endif

namespace embed::config {

    inline constexpr unsigned kMaxCores = MCFRAME_MAX_CORES;

    inline constexpr unsigned kMaxPriority = MCFRAME_MAX_PRIORITIES;

    inline constexpr uint32_t kTimeSliceTicks = MCFRAME_TIME_SLICE_TICKS;

    inline constexpr uint32_t kMinStackWords = MCFRAME_MIN_STACK_WORDS;

    static_assert(kMaxCores == 1u,
        "MCFRAME_MAX_CORES > 1 запрещён: SMP не поддерживается (планировщик, таймер и heap защищены только локальной критической секцией)");
    static_assert(kMaxPriority >= 2u, "нужно минимум 2 уровня приоритета");
    static_assert(kMaxPriority <= 32u, "маска приоритетов 32-битная");

} // namespace embed::config
