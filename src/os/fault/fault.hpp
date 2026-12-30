// Посмертная диагностика отказов: снимок кадра исключения и регистров ядра,
// запись в .noinit + BKP-метка, отчёт через platform_log_line и сброс MCU.
// Без malloc/Lock/планировщика: безопасно в любой момент, в том числе до старта ОС.
#pragma once

#include "../common.hpp"
#include <cstdint>
#include <cstddef>

namespace embed {

/// Имя текущей задачи; слабая заглушка в загрузчике (nullptr).
extern "C" const char* mcframe_fault_task_name() noexcept;

namespace fault {

/// Причина аварии: значения входят в BKP-метку, нумерацию не менять.
enum class Kind : uint32_t {
    Unknown       = 0u,
    HardFault     = 1u,
    MemManage     = 2u,
    BusFault      = 3u,
    UsageFault    = 4u,
    Assert        = 5u,
    Panic         = 6u,
    StackOverflow = 7u,
    Watchdog      = 8u
};

/// Магия записи: 'MCFA' (MCFrame Fault).
inline constexpr uint32_t kMagic   = 0x4D434641u;
inline constexpr uint16_t kVersion = 1u;

/// Индекс BKP: 0..4 — watchdog, 5..8 — OTA (note_base=5), 9 — авария; при смене note_base не занять 9.
inline constexpr uint32_t kNoteIndex = 9u;
inline constexpr uint16_t kNoteMagic = 0xFA00u;   // старший байт метки

/// Компактная запись в .noinit: переживает reset, но не потерю питания.
struct Record {
    uint32_t magic   = 0u;
    uint16_t version = 0u;
    uint16_t kind    = 0u;
    uint32_t tick    = 0u;     // тик ОС, если был известен
    uint32_t pc      = 0u;
    uint32_t lr      = 0u;
    uint32_t psr     = 0u;
    uint32_t sp      = 0u;
    uint32_t r0      = 0u;
    uint32_t r1      = 0u;
    uint32_t r2      = 0u;
    uint32_t r3      = 0u;
    uint32_t r12     = 0u;
    uint32_t cfsr    = 0u;
    uint32_t hfsr    = 0u;
    uint32_t mmfar   = 0u;
    uint32_t bfar    = 0u;
    uint32_t line    = 0u;
    char     task[8] = {};
    char     where[12] = {};
    uint32_t crc     = 0u;
};

/// Что снять с места аварии. Заполняет платформа (у неё есть SCB) или тест.
struct Info {
    Kind        kind  = Kind::Unknown;
    uint32_t    pc    = 0u;
    uint32_t    lr    = 0u;
    uint32_t    psr   = 0u;
    uint32_t    sp    = 0u;
    uint32_t    r0    = 0u;
    uint32_t    r1    = 0u;
    uint32_t    r2    = 0u;
    uint32_t    r3    = 0u;
    uint32_t    r12   = 0u;
    uint32_t    cfsr  = 0u;
    uint32_t    hfsr  = 0u;
    uint32_t    mmfar = 0u;
    uint32_t    bfar  = 0u;
    uint32_t    tick  = 0u;
    uint32_t    line  = 0u;
    const char* task  = nullptr;
    const char* file  = nullptr;
};

/// Загрузить запись после сброса; true — авария была. Идемпотентна.
bool init() noexcept;

/// Была ли зафиксирована авария (в .noinit или в BKP-метке).
bool was_fault_reset() noexcept;

/// Последняя запись или nullptr, если аварии не было.
const Record* last() noexcept;

/// Стереть запись и BKP-метку (например, после успешного отчёта).
void clear() noexcept;

/// Сохранить снимок; MCU не сбрасывает (это handle()/panic()).
void capture(const Info& info) noexcept;

/// Напечатать отчёт через platform_log_line.
void report() noexcept;

/// Человекочитаемое имя причины.
const char* kind_name(Kind k) noexcept;

/// Аварийный сброс. НЕ возвращается.
[[noreturn]] void panic(Kind kind, const char* file, uint32_t line) noexcept;

/// Переполнение стека, обнаруженное в переключении контекста.
[[noreturn]] void stack_overflow(const char* task) noexcept;

} // namespace fault
} // namespace embed

/// Проверка инварианта: пишет запись и перезагружает MCU (без stdio).
#define MCFRAME_ASSERT(cond)                                                   \
    ((cond) ? static_cast<void>(0)                                             \
            : ::embed::fault::panic(::embed::fault::Kind::Assert,              \
                                    __FILE__, static_cast<uint32_t>(__LINE__)))

/// Безусловная авария с заданной причиной.
#define MCFRAME_PANIC(kind)                                                    \
    (::embed::fault::panic((kind), __FILE__, static_cast<uint32_t>(__LINE__)))
