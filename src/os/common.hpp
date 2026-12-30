#pragma once

#include <cstdint>
#include "iplatform.hpp"   // даёт Size/Address/CoreId/... и platform::ops()

namespace embed {

    // Тонкие обёртки над platform::ops(); Lock реентерабелен, если платформа
    // сохраняет и восстанавливает маску прерываний.
    [[nodiscard]] inline uint32_t platform_critical_enter() noexcept {
        return platform::ops().critical_enter();
    }
    inline void platform_critical_exit(uint32_t state) noexcept {
        platform::ops().critical_exit(state);
    }

    /// RAII-блокировка критической секции.
    struct Lock
    {
        uint32_t state_;
        bool     active_;
        Lock() noexcept
            : state_(platform::ops().critical_enter()), active_(true) {}
        ~Lock() noexcept {
            if (active_) platform::ops().critical_exit(state_);
        }

        Lock(const Lock&)            = delete;
        Lock& operator=(const Lock&) = delete;
    };

    /// Досрочно покинуть критическую секцию (перед блокировкой задачи);
    /// повторный вызов в деструкторе — безопасный no-op.
    inline void unlock_early(Lock& l) noexcept {
        if (!l.active_) return;
        platform::ops().critical_exit(l.state_);
        l.state_  = 0u;
        l.active_ = false;
    }

    enum class Status : int
    {
        Ok = 0,
        InvalidArg,
        NoMemory,
        Busy,
        Timeout,
        NotFound,
        AlreadyExists,
        PermissionDenied,
        NotSupported,
        HardwareError,
        Unavailable,
        Fault,
        Aborted,
        TimeNotSynced,
        Overflow,
        Corruption
    };

    using Handle        = unsigned int;
    using ThreadId      = unsigned short;
    using ProcessId     = unsigned short;
    using IrqNumber     = unsigned short;
    using Milliseconds  = unsigned int;
    using Microseconds  = unsigned int;

    /// Сентинел «ждать бесконечно»; отдельный тип, чтобы не спутать с таймаутом.
    using Timeout = uint64_t;
    constexpr Timeout WaitForever = ~Timeout{0};

    /// Сентинел «срока нет» = max uint32_t: min() работает как «нет
    /// ограничения», а арифметика по нему не ведётся.
    inline constexpr uint32_t kNoDeadline = 0xFFFFFFFFu;

    /// Маркер дна стека; значение обязано совпадать у платформы и ядра.
    inline constexpr uint32_t kStackGuardMagic = 0xDEADBEEFu;

    using task_func = void (*)(void* ctx);

    enum class Access : unsigned char
    {
        None = 0,
        Read,
        Write,
        ReadWrite,
        Execute
    };

    namespace dma {
        enum class Direction : uint8_t {
            MemToMem,
            MemToPeriph,
            PeriphToMem,
            PeriphToPeriph
        };
        enum class TransferSize : uint8_t {
            Byte,
            HalfWord,
            Word
        };

        enum class Priority : uint8_t {
            Low = 0,
            Medium,
            High,
            VeryHigh
        };

        enum class Trigger : uint8_t {
            Software,
            Hardware
        };

        /// Форма цикла передачи; инкремент адреса — флаг BufferConfig::increment.
        enum class BurstMode : uint8_t {
            Single,
            Circular
        };

        struct BufferConfig {
            void*  buffer;
            Size   bytes;
            bool   increment;
        };
    }
}
