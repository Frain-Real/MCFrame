// platforms/stm32/fault_frame.hpp
// ---------------------------------------------------------------------------
// Разбор аппаратного фрейма исключения Cortex-M для fault-обработчика.
// Вынесено из platform_ops.cpp, чтобы раскладку можно было проверить
// host-тестом без ARM-ассемблера.
//
// EXC_RETURN:
//   бит 2 (0x04): 0 — кадр на MSP (Handler mode), 1 — на PSP (Thread mode).
//                 Стек выбирает ассемблерная обёртка, сюда приходит уже
//                 указатель на нужный кадр;
//   бит 4 (0x10): 0 — кадр расширен FPU (S0–S15, FPSCR, reserved),
//                 1 — базовый кадр.
//
// Базовый кадр (8 слов): R0,R1,R2,R3,R12,LR,PC,xPSR.
// FPU-кадр (26 слов):    18 слов FPU-префикса, затем тот же базовый кадр.
// ---------------------------------------------------------------------------
#pragma once

#include <cstdint>

namespace embed::stm32 {

inline constexpr uint32_t kExceptionFrameWords    = 8u;
inline constexpr uint32_t kFpuFramePrefixWords    = 18u;

struct FaultFrame {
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

inline FaultFrame decode_fault_frame(const uint32_t* frame,
                                     uint32_t exc_return) noexcept {
    const bool extended = is_fpu_frame(exc_return);
    const uint32_t prefix = extended ? kFpuFramePrefixWords : 0u;

    FaultFrame out{};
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

} // namespace embed::stm32
