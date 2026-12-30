// Контракт ядра и платформы: embed::platform::ops() реализуется одной
// платформой; все поля Ops непусты (проверка в os_boot()).
#pragma once

#include <cstdint>
#include <cstddef>

namespace embed {

// Size — size_t, иначе на 64-битном хосте ломается адресная арифметика.
using Size      = std::size_t;
using Address   = uintptr_t;
using CoreId    = unsigned char;
using Priority  = unsigned char;
using Callback_h = void (*)(void* arg);

namespace platform {

#define OS_PLATFORM_FN noexcept

/// Что платформа умеет из энергосбережения.
enum class PowerCaps : uint32_t {
    None          = 0u,
    Sleep         = 1u << 0,
    DeepSleep     = 1u << 1,
    StaticProfile = 1u << 2
};

/// Выбирается до старта системного тика: смена на ходу ломает SysTick,
/// baud и прескалер АЦП.
enum class PowerProfile : uint32_t {
    Performance = 0u,
    LowPower    = 1u
};

/// Операции энергосбережения.
struct PowerOps {
    uint32_t (*caps)() OS_PLATFORM_FN;
    uint32_t (*sysclk_hz)() OS_PLATFORM_FN;
    /// Только до запуска системного тика; возврат — фактическая частота, 0 — отказ.
    uint32_t (*set_profile)(uint32_t profile) OS_PLATFORM_FN;
    uint32_t (*deep_sleep_horizon_ms)() OS_PLATFORM_FN;
    /// Гранулярность пробуждения, мс (0 — точная): RTC STM32F1 будит с точностью до секунды.
    uint32_t (*deep_sleep_granularity_ms)() OS_PLATFORM_FN;
    /// Войти в DeepSleep не дольше max_ms; возврат — фактически проспанное время,
    /// 0 — не вошли. Обязана остановить тик, вооружить пробуждение и восстановить тактирование.
    uint32_t (*deep_sleep)(uint32_t max_ms) OS_PLATFORM_FN;
};

// IWDG считает от LSI и защищает уснувшее устройство; WWDG в контракт не входит.

/// Что платформа умеет в сторожевом таймере.
enum class WatchdogCaps : uint32_t {
    None        = 0u,
    Hardware    = 1u << 0,
    ResetCause  = 1u << 1,
    BackupNote  = 1u << 2,
    Stoppable   = 1u << 3
};

/// Причина последнего сброса; Unknown — платформа не умеет её читать.
enum class ResetCause : uint32_t {
    Unknown             = 0u,
    PowerOn             = 1u << 0,
    Pin                 = 1u << 1,
    Software            = 1u << 2,
    IndependentWatchdog = 1u << 3,
    WindowWatchdog      = 1u << 4,
    LowPower            = 1u << 5
};

/// Операции сторожа; без таймера caps() == None.
struct WatchdogOps {
    uint32_t (*caps)() OS_PLATFORM_FN;
    /// Не меньше requested_ms; меньше нельзя — ядро не успеет сохранить диагностику.
    uint32_t (*closest_timeout_ms)(uint32_t requested_ms) OS_PLATFORM_FN;
    /// Для независимого таймера запуск необратим.
    bool (*start)(uint32_t timeout_ms) OS_PLATFORM_FN;
    void (*kick)() OS_PLATFORM_FN;
    /// false — железо не умеет или уже не может остановиться.
    bool (*stop)() OS_PLATFORM_FN;
    /// Отметка в регистрах, переживающих сброс; false — не поддержано.
    bool (*note_write)(uint32_t index, uint16_t value) OS_PLATFORM_FN;
    uint16_t (*note_read)(uint32_t index) OS_PLATFORM_FN;
    /// Чтение сбрасывает флаги (RCC_CSR), поэтому ядро запоминает результат.
    uint32_t (*read_reset_cause)() OS_PLATFORM_FN;
};

// Запись по нестёртому месту обязана вернуть false.

/// Что платформа умеет во встроенной Flash.
enum class FlashCaps : uint32_t {
    None      = 0u,
    Internal  = 1u << 0,
    Lockable  = 1u << 1,
    ErasePage = 1u << 2
};

/// Операции встроенной Flash; без неё caps() == None и отказ, а не мнимый успех.
struct FlashOps {
    uint32_t (*caps)() OS_PLATFORM_FN;
    uint32_t (*base)() OS_PLATFORM_FN;
    uint32_t (*capacity)() OS_PLATFORM_FN;
    /// 0 — стирание не поддержано.
    uint32_t (*page_size)() OS_PLATFORM_FN;
    /// 1 — побайтно.
    uint32_t (*write_granularity)() OS_PLATFORM_FN;
    /// false — не удалось (защита Option Bytes).
    bool (*unlock)() OS_PLATFORM_FN;
    /// Безопасна при повторном вызове.
    void (*lock)() OS_PLATFORM_FN;
    /// addr и len кратны page_size(), участок внутри Flash.
    bool (*erase)(uint32_t addr, uint32_t len) OS_PLATFORM_FN;
    /// Место обязано быть стёрто; смещение и длину выравнивает платформа.
    bool (*program)(uint32_t addr, const void* data, uint32_t len) OS_PLATFORM_FN;
    bool (*read)(uint32_t addr, void* data, uint32_t len) OS_PLATFORM_FN;
};

// Политика перехода — в os/boot, здесь только механика.

/// Что платформа умеет в части перехода к другой прошивке.
struct BootOps {
    /// Адрес таблицы векторов текущей прошивки (SCB->VTOR).
    uint32_t (*image_base)() OS_PLATFORM_FN;
    /// Похож ли участок на образ (SP в RAM, сброс внутри и с Thumb);
    /// не проверка целостности, а защита от прыжка в 0xFF.
    bool (*image_plausible)(uint32_t addr, uint32_t capacity) OS_PLATFORM_FN;
    /// Запретить прерывания, остановить тик, установить VTOR, взять SP и уйти
    /// на сброс. На МКУ не возвращается, на стенде возвращает true.
    bool (*jump)(uint32_t addr) OS_PLATFORM_FN;
    /// VTOR на addr: обработчики слота должны попадать в его таблицу.
    void (*relocate_vectors)(uint32_t addr) OS_PLATFORM_FN;
};

/// Набор операций платформы.
struct Ops {
    // enter() возвращает прежнюю маску (PRIMASK/уровень вложенности), exit() — восстанавливает.
    uint32_t (*critical_enter)() OS_PLATFORM_FN;
    void     (*critical_exit)(uint32_t state) OS_PLATFORM_FN;

    uint32_t (*core_count)() OS_PLATFORM_FN;
    uint32_t (*current_core)() OS_PLATFORM_FN;

    // Заставить ядро core перепланировать задачи; nullptr у одноядерной платформы.
    bool (*send_ipi)(uint32_t core) OS_PLATFORM_FN;

    void      (*start_first_task)(uint32_t* sp) OS_PLATFORM_FN;
    void      (*trigger_context_switch)() OS_PLATFORM_FN;
    uint32_t* (*save_context)() OS_PLATFORM_FN;
    void      (*load_context)(uint32_t* sp) OS_PLATFORM_FN;

    void (*timer_init)() OS_PLATFORM_FN;
    bool (*timer_can_period_ms)(uint32_t period_ms) OS_PLATFORM_FN;
    void (*timer_set_period_ms)(uint32_t period_ms) OS_PLATFORM_FN;
    void (*timer_start)() OS_PLATFORM_FN;
    void (*timer_stop)() OS_PLATFORM_FN;

    // Адреса памяти приходят из линкера через платформу.
    uint8_t*  (*heap_base)() OS_PLATFORM_FN;
    Size      (*heap_capacity)() OS_PLATFORM_FN;
    uint32_t* (*stack_pool_base)() OS_PLATFORM_FN;
    Size      (*stack_pool_capacity)() OS_PLATFORM_FN;   // в СЛОВАХ (uint32_t)

    bool      (*has_ext_ram)() OS_PLATFORM_FN;
    uint32_t* (*ext_ram_base)() OS_PLATFORM_FN;
    Size      (*ext_ram_capacity)() OS_PLATFORM_FN;      // в СЛОВАХ

    bool (*has_ext_rom)() OS_PLATFORM_FN;
    Size (*ext_rom_capacity)() OS_PLATFORM_FN;           // в БАЙТАХ
    bool (*ext_rom_read)(uint32_t offset, uint8_t* buf, uint32_t len) OS_PLATFORM_FN;
    bool (*ext_rom_write)(uint32_t offset, const uint8_t* buf, uint32_t len) OS_PLATFORM_FN;
    bool (*ext_rom_erase)(uint32_t offset, uint32_t len) OS_PLATFORM_FN;

    void      (*stack_paint)(uint32_t* stack, uint32_t words) OS_PLATFORM_FN;
    uint32_t* (*stack_init_frame)(uint32_t* sp, void (*fn)(void*), void* ctx) OS_PLATFORM_FN;

    void (*idle)() OS_PLATFORM_FN;

    // Драйвер ADC регистрирует обработчик, платформа вызывает его из IRQ.
    void (*adc_bind)(void (*on_irq)() noexcept) OS_PLATFORM_FN;

    // Драйвер I2C регистрирует точки входа при открытии: обработчик в таблице
    // векторов есть всегда, а драйвер нужен не каждому образу.
    void (*i2c_bind)(void (*on_ev)() noexcept, void (*on_er)() noexcept) OS_PLATFORM_FN;

    // Вместо stdio: printf тянет newlib и float.
    void (*log)(const char* str) OS_PLATFORM_FN;

    // Таблицы непусты: неподдерживаемое подсистема заявляет caps() == None.
    const PowerOps* power;
    const WatchdogOps* watchdog;
    const BootOps* boot;
    const FlashOps* flash;

    // Точка невозврата для panic()/fault: перезапустить MCU, а не вернуться.
    void (*reset)() OS_PLATFORM_FN;

    // Отдельные Fault-исключения; на Cortex-M3 иначе escalate в HardFault.
    void (*fault_enable)() OS_PLATFORM_FN;
};

const Ops& ops() OS_PLATFORM_FN;

/// Проверка полноты контракта: false и диагностика при незаполненном поле.
bool validate() OS_PLATFORM_FN;

} // namespace platform
} // namespace embed

namespace embed {
    /// Вывод через платформенный лог; stdio в ядро не тянется.
    inline void platform_log_line(const char* str) noexcept {
        if (str != nullptr && platform::ops().log != nullptr) {
            platform::ops().log(str);
        }
    }
} // namespace embed
