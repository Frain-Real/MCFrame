// platforms/common/platform_ops_common.hpp
// ---------------------------------------------------------------------------
// Общая часть platform::Ops для STM32F1 (Cortex-M3) и STM32F4/G4 (Cortex-M4):
//   * заполнение fault::Info из разобранного кадра аварии;
//   * завершение Fault-обработчика (аварийный сброс или вечное ожидание);
//   * проверка полноты таблицы Ops;
//   * макрос сильных обработчиков исключений (asm-обёртки на fault_c).
//
// Платформенно-зависимого здесь нет: SCB один и тот же в ARMv7-M, поэтому
// заголовок подключается ПОСЛЕ CMSIS-заголовка (stm32f10x.h/stm32m4_min.h),
// иначе SCB не объявлен. Тело fault_c и вызовы MCFRAME_FAULT_WRAPPER остаются
// в platform_ops.cpp конкретной платформы: определения обязаны жить в
// platform_ops.o, который линкуется всегда (см. комментарий в .cpp).
// ---------------------------------------------------------------------------
#pragma once

#include "../../os/iplatform.hpp"
#include "../../os/fault/fault.hpp"
#include "../../arch/armv7m/frame.hpp"

#include <cstdint>

namespace embed::platform::detail {

/// Заполнить fault::Info полями кадра исключения и регистров SCB.
/// В тихом режиме (MCFRAME_FAULT_REPORT=0) поля для отчёта не копируются —
/// не тратим на них Flash/RAM.
inline void fault_fill_info(const embed::arch::armv7m::ExceptionFrame& ff,
                            uint32_t kind,
                            embed::fault::Info& info) noexcept {
    info.kind = static_cast<embed::fault::Kind>(kind + 1u);
    info.pc   = ff.pc;
    info.lr   = ff.lr;
    info.cfsr = SCB->CFSR;

#if !defined(MCFRAME_FAULT_REPORT) || (MCFRAME_FAULT_REPORT)
    info.psr   = ff.psr;
    info.r0    = ff.r0;
    info.r1    = ff.r1;
    info.r2    = ff.r2;
    info.r3    = ff.r3;
    info.r12   = ff.r12;
    info.sp    = ff.sp;
    info.hfsr  = SCB->HFSR;
    info.mmfar = SCB->MMFAR;
    info.bfar  = SCB->BFAR;
#endif
}

/// Завершение Fault-обработчика: аварийный сброс, если платформа его умеет,
/// иначе — вечное ожидание (возвращаться в сбойный код нельзя).
[[noreturn]] inline void fault_reset_or_hang() noexcept {
    const embed::platform::Ops& ops = embed::platform::ops();
    if (ops.reset != nullptr) ops.reset();
    for (;;) {
        __asm volatile("" ::: "memory");
    }
}

/// Проверка полноты таблицы Ops: то, что не может проверить компилятор.
/// Отсутствие обязательного указателя проявилось бы разыменованием nullptr
/// в самом «тихом» месте системы (idle-задача, тик сторожа, загрузчик, запись
/// слота OTA), поэтому проверяем все поля, которые вызываются безусловно.
inline bool validate_ops(const embed::platform::Ops& ops) noexcept {
    if (ops.power == nullptr) return false;
    if (ops.power->caps == nullptr) return false;
    if (ops.power->sysclk_hz == nullptr) return false;
    if (ops.power->set_profile == nullptr) return false;
    if (ops.power->deep_sleep == nullptr) return false;
    if (ops.power->deep_sleep_horizon_ms == nullptr) return false;
    if (ops.power->deep_sleep_granularity_ms == nullptr) return false;

    // Сторожевой таймер: его отсутствие проявилось бы падением в прерывании
    // тика — то есть ровно там, где защита от зависаний и нужна.
    if (ops.watchdog == nullptr) return false;
    if (ops.watchdog->caps == nullptr) return false;
    if (ops.watchdog->closest_timeout_ms == nullptr) return false;
    if (ops.watchdog->start == nullptr) return false;
    if (ops.watchdog->kick == nullptr) return false;
    if (ops.watchdog->stop == nullptr) return false;

    // Переход к другой прошивке: его отсутствие проявилось бы отказом
    // загрузчика ровно в тот момент, когда исправлять уже нечего.
    if (ops.i2c_bind == nullptr) return false;
    if (ops.boot == nullptr) return false;
    if (ops.boot->image_base == nullptr) return false;
    if (ops.boot->image_plausible == nullptr) return false;
    if (ops.boot->jump == nullptr) return false;
    if (ops.boot->relocate_vectors == nullptr) return false;

    // Встроенная Flash: её отсутствие проявилось бы отказом записи посреди
    // обновления — то есть когда слот уже стёрт, а откатиться некуда.
    if (ops.flash == nullptr) return false;
    if (ops.flash->caps == nullptr) return false;
    if (ops.flash->capacity == nullptr) return false;
    if (ops.flash->page_size == nullptr) return false;
    if (ops.flash->write_granularity == nullptr) return false;
    if (ops.flash->unlock == nullptr) return false;
    if (ops.flash->lock == nullptr) return false;
    if (ops.flash->erase == nullptr) return false;
    if (ops.flash->program == nullptr) return false;
    if (ops.flash->read == nullptr) return false;

    // Аварийный сброс: без него panic()/Fault не смогли бы завершиться.
    if (ops.reset == nullptr) return false;
    if (ops.fault_enable == nullptr) return false;
    return true;
}

} // namespace embed::platform::detail

// Сильные обработчики исключений: asm-обёртка выбирает стек (MSP/PSP),
// кладёт EXC_RETURN в r1, номер исключения в r2 и уходит на общий fault_c.
// Разворачивается в platform_ops.cpp, чтобы определения попали в .o,
// который линкуется всегда (startup содержит слабые алиасы на Default_Handler).
#define MCFRAME_FAULT_WRAPPER(name, kind_value)                                \
    extern "C" void name(void) __attribute__((naked, used));                   \
    extern "C" void name(void) {                                               \
        __asm volatile(                                                        \
            "tst lr, #4          \n"                                          \
            "ite eq              \n"                                          \
            "mrseq r0, msp       \n"                                          \
            "mrsne r0, psp       \n"                                          \
            "mov r1, lr          \n"                                          \
            "movs r2, #" #kind_value " \n"                                    \
            "b fault_c           \n");                                        \
    }
