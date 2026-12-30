// arch/armv7m/frame.hpp
// ---------------------------------------------------------------------------
// Построение стартового фрейма задачи. Вынесено из context.cpp, чтобы
// раскладку можно было проверить host-тестом без ARM-ассемблера.
//
// FPU-фрейм (bool fpu=true):
//   [0..7]   R4..R11
//   [8..23]  S16..S31
//   [24..39] S0..S15
//   [40]     FPSCR
//   [41]     reserved
//   [42..49] R0,R1,R2,R3,R12,LR,PC,xPSR
// Итого 50 слов (200 Б).
//
// Без FPU:
//   [0..7] R4..R11, [8] R0, [9..11] R1..R3, [12] R12, [13] LR,
//   [14] PC, [15] xPSR. Итого 16 слов.
// ---------------------------------------------------------------------------
#pragma once

#include <cstdint>

namespace embed::arch::armv7m {

inline void task_exit_loop() noexcept {
    for (;;) __asm volatile("nop");
}

inline uint32_t* build_task_frame(uint32_t* sp, void (*fn)(void*), void* ctx,
                                  bool fpu) noexcept {
    if (sp == nullptr || fn == nullptr) return nullptr;
    sp = reinterpret_cast<uint32_t*>(
        reinterpret_cast<uintptr_t>(sp) & ~static_cast<uintptr_t>(0x07u));

    if (fpu) {
        *--sp = 0x01000000u;                                    // xPSR
        *--sp = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(fn));
        *--sp = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&task_exit_loop));
        *--sp = 0x12121212u;                                    // R12
        *--sp = 0x03030303u;
        *--sp = 0x02020202u;
        *--sp = 0x01010101u;
        *--sp = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ctx));
        *--sp = 0u;                                             // reserved
        *--sp = 0u;                                             // FPSCR
        for (uint32_t i = 0u; i < 16u; ++i) *--sp = 0u;         // S15..S0
        for (uint32_t i = 0u; i < 16u; ++i) *--sp = 0u;         // S31..S16
        *--sp = 0x11111111u;
        *--sp = 0x10101010u;
        *--sp = 0x09090909u;
        *--sp = 0x08080808u;
        *--sp = 0x07070707u;
        *--sp = 0x06060606u;
        *--sp = 0x05050505u;
        *--sp = 0x04040404u;
    } else {
        *--sp = 0x01000000u;
        *--sp = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(fn));
        *--sp = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&task_exit_loop));
        *--sp = 0x12121212u;
        *--sp = 0x03030303u;
        *--sp = 0x02020202u;
        *--sp = 0x01010101u;
        *--sp = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ctx));
        *--sp = 0x11111111u;
        *--sp = 0x10101010u;
        *--sp = 0x09090909u;
        *--sp = 0x08080808u;
        *--sp = 0x07070707u;
        *--sp = 0x06060606u;
        *--sp = 0x05050505u;
        *--sp = 0x04040404u;
    }
    return sp;
}

// ── Разбор аппаратного фрейма исключения (fault-обработчик) ────────────────
// EXC_RETURN: бит 2 (0x04) выбирает стек (0 — MSP, 1 — PSP; ассемблерная
// обёртка уже передала нужный указатель), бит 4 (0x10) — раскладку кадра
// (0 — расширен FPU, 1 — базовый). Базовый кадр: R0,R1,R2,R3,R12,LR,PC,xPSR
// (8 слов). FPU-кадр: 18 слов префикса (S0–S15, FPSCR, reserved), затем он же
// (26 слов). Раньше fault-обработчик всегда читал PC из frame[6], и на FPU
// в отчёт попадал адрес из регистра.

inline constexpr uint32_t kExceptionFrameWords = 8u;
inline constexpr uint32_t kFpuFramePrefixWords = 18u;

struct ExceptionFrame {
    uint32_t r0;
    uint32_t r1;
    uint32_t r2;
    uint32_t r3;
    uint32_t r12;
    uint32_t lr;
    uint32_t pc;
    uint32_t psr;
    uint32_t sp;       // адрес базового кадра (SP после входа в исключение)
    uint32_t words;    // размер кадра в словах
    bool     extended; // кадр расширен FPU
};

inline bool is_fpu_frame(uint32_t exc_return) noexcept {
    return (exc_return & 0x10u) == 0u;
}

inline ExceptionFrame decode_exception_frame(const uint32_t* frame,
                                             uint32_t exc_return) noexcept {
    const bool extended = is_fpu_frame(exc_return);
    const uint32_t prefix = extended ? kFpuFramePrefixWords : 0u;

    ExceptionFrame out{};
    out.r0       = frame[prefix + 0u];
    out.r1       = frame[prefix + 1u];
    out.r2       = frame[prefix + 2u];
    out.r3       = frame[prefix + 3u];
    out.r12      = frame[prefix + 4u];
    out.lr       = frame[prefix + 5u];
    out.pc       = frame[prefix + 6u];
    out.psr      = frame[prefix + 7u];
    out.sp       = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(frame));
    out.words    = prefix + kExceptionFrameWords;
    out.extended = extended;
    return out;
}

} // namespace embed::arch::armv7m
