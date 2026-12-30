// Точка входа приложения: порядок инициализации ядра ОС.
#include "os/boot/boot.hpp"
#include "os/boot/boot_app.hpp"
#include "os/common.hpp"
#include "os/config/time_config.hpp"
#include "os/core/memory/memory_manager.hpp"
#include "os/core/task/sheduler.hpp"
#include "os/fault/fault.hpp"
#include "os/power/power.hpp"
#include "os/time/rtc.hpp"
#include "os/watchdog/watchdog.hpp"

#include "board.hpp"
#include "user_app.hpp"

#ifdef MCFRAME_TARGET_MCU
  #include "power_stm32.hpp"   // энергосбережение платформы (RTC, профиль частоты)
#else
  #include "boot_mock.hpp"             // модель перехода к другой прошивке
  #include "platform_power_mock.hpp"   // модель «железа» энергосбережения на ПК
#endif

using namespace embed;
using namespace embed::config;

// Минимальное приложение для слота (STM32F103RB — 50 КБ): демонстрации
// выключаются, а с --gc-sections их код не попадает в образ.
#ifndef MCFRAME_APP_MINIMAL
#define MCFRAME_APP_MINIMAL 0
#endif

namespace {

/// Размеры, разрешённые ядру (обрезаются до региона линкера; 0 — регион не
/// нужен и RAM не тратится). Примеру нужна небольшая куча для самотеста.
#ifdef MCFRAME_TARGET_MCU
constexpr Size kHeapBytes      = 512u;   // регион задаёт линкер
#else
constexpr Size kHeapBytes      = 4096u;  // на mock линкер регион не ограничивает
#endif
constexpr Size kStackPoolWords = 0u;    // все стеки задач статические

} // namespace

int main() {
    // Приложение в слоте наследует VTOR загрузчика: таблицу нужно переставить
    // до первого прерывания. SystemInit общий для образов, смещение ему не передать.
    if (boot::relocate_vectors_to_self() != Status::Ok) {
        platform_log_line("MCFrame: vector table relocation failed");
    }

    // Адреса регионов задаёт платформа (на STM32 — линкер), не константы в коде.
    if (g_memory_manager.init(kHeapBytes, kStackPoolWords) != Status::Ok) {
        platform_log_line("MCFrame: memory init failed");
        return 1;
    }
    platform_log_line("MCFrame: memory ok");
    if (!g_memory_manager.heap_available()) {
        platform_log_line("MCFrame: heap disabled (linker region is 0)");
    }

    if (!platform::validate()) {
        platform_log_line("MCFrame: platform contract incomplete");
        return 1;
    }

    // BSP не тянем в минимальной slot-сборке: там важен каждый байт.
#if !MCFRAME_APP_MINIMAL
    board::init();
#endif

    // Профиль частоты применяется ДО настройки периферии и тика: SysTick,
    // baud USART, CCR I2C и прескалер АЦП считаются от PCLK.
#ifdef MCFRAME_TARGET_MCU
    {
        stm32::power::Config pcfg{};
        // Профиль выбирается один раз на загрузку; LowPower (8 МГц) — только для постоянной работы.
        pcfg.profile = platform::PowerProfile::Performance;

        // STOP выключен по умолчанию: нужен проверенный источник пробуждения —
        // -DMCFRAME_STM32_DEEP_SLEEP=ON и кварц 32.768 кГц (или согласие на LSI).
        pcfg.deep_sleep_enabled = false;
        pcfg.rtc_clock          = stm32::power::RtcClock::Lsi;

        if (stm32::power::init(pcfg) != Status::Ok) {
            platform_log_line("MCFrame: platform power init failed");
            return 1;
        }
    }
#endif

    OsTimer::Config cfg{};
    cfg.min_tick_ms     = 1;
    cfg.max_tick_ms     = 1000;
    cfg.default_tick_ms = 10;
    cfg.alarm_tick_ms   = 1000;
    cfg.max_catchup     = 3;
    if (OsTimer::Init(cfg) != Status::Ok) {
        platform_log_line("MCFrame: timer init failed");
        return 1;
    }

    // TimeNotSynced — нормальное состояние для платы без RTC/батарейки.
    (void)rtc::WallClock::instance().init();

    // Тоже до старта тика: init() супервизора — место применения профиля частоты.
    power::Config pcfg{};
    pcfg.window_ms           = 1000u;      // окно измерения нагрузки
    pcfg.allow_deep_sleep    = true;       // решение принимает супервизор
    pcfg.deep_sleep_min_ms   = 8u;         // порог окупаемости входа в STOP
    pcfg.deep_sleep_max_ms   = 60000u;     // просыпаться не реже раза в минуту
    if (power::Supervisor::instance().init(pcfg) != Status::Ok) {
        platform_log_line("MCFrame: power supervisor init failed");
        return 1;
    }

#ifndef MCFRAME_TARGET_MCU
    // Хост: модель сна на 4 с, чтобы демонстрация дошла до DeepSleep.
    {
        mock_platform::power_model().deep_horizon_ms     = 4000u;
        mock_platform::power_model().deep_granularity_ms = 1000u;
    }
#endif

    // init() один раз читает причину сброса (RCC_CSR снимает флаги) и сообщает
    // супервизору запас сна. IWDG запускается позже — Service::start().
    watchdog::Config wcfg{};
    wcfg.mode              = watchdog::Mode::Warning;
    wcfg.check_period_ms   = 100u;    // задержка обнаружения просрочки
    wcfg.max_stall_ms      = 2000u;   // стирание Flash/калибровка — до 2 с
    wcfg.on_warning        = &user_app_watchdog_warning;
    if (watchdog::Service::instance().init(wcfg) != Status::Ok) {
        platform_log_line("MCFrame: watchdog init failed");
        return 1;
    }

    scheduler& sched = scheduler::instance();
    if (sched.init() != Status::Ok) {
        platform_log_line("MCFrame: scheduler init failed");
        return 1;
    }

    // Запись о прошлом Fault печатаем до старта задач, пока лог работает.
#if MCFRAME_FAULT_REPORT
    if (fault::was_fault_reset()) {
        fault::report();
        fault::clear();
    }
#endif

    // Хуки — до старта тика: супервизор должен видеть прерванную задачу до её смены.
    if (OsTimer::RegisterSystemHook(&power::Supervisor::tick_hook, nullptr) != Status::Ok) {
        platform_log_line("MCFrame: power hook registration failed");
        return 1;
    }
    // Если тик умрёт, сторож перестанет кормить таймер и устройство сбросится.
    if (OsTimer::RegisterSystemHook(&watchdog::Service::tick_hook, nullptr) != Status::Ok) {
        platform_log_line("MCFrame: watchdog hook registration failed");
        return 1;
    }
    if (OsTimer::RegisterSystemHook(&scheduler::tick_hook, nullptr) != Status::Ok) {
        platform_log_line("MCFrame: hook registration failed");
        return 1;
    }

    if (OsTimer::Start() != Status::Ok) {
        platform_log_line("MCFrame: timer start failed");
        return 1;
    }

    if (user_app_register(sched) != Status::Ok) {
        platform_log_line("MCFrame: task registration failed");
        return 1;
    }

#if !MCFRAME_APP_MINIMAL
    if (user_app_selftest() != Status::Ok) {
        platform_log_line("MCFrame: selftest failed");
        return 1;
    }

    if (user_app_adc_demo() != Status::Ok) {
        platform_log_line("MCFrame: ADC demo failed");
        return 1;
    }

    if (user_app_async_demo() != Status::Ok) {
        platform_log_line("MCFrame: async io demo failed");
        return 1;
    }
#endif

#ifndef MCFRAME_TARGET_MCU
    // Хост: имитируем образ, загруженный загрузчиком в слот A (иначе OTA недоступна).
    mock_platform::boot_model().vectors = boot::kBoard.slot_offset[0];
#endif

    // OTA инициализируется после запуска времени (нужны таймауты сессии и
    // сторож); задача приёма начнёт выполняться только после sched.start().
    if (user_app_ota_init() != Status::Ok) {
        platform_log_line("MCFrame: OTA init failed");
        return 1;
    }

    // Участники регистрируются до start(): аппаратный таймаут считается по их срокам.
    if (user_app_watchdog_register() != Status::Ok) {
        platform_log_line("MCFrame: watchdog participants failed");
        return 1;
    }

    platform_log_line("MCFrame: tasks registered, starting");
#if !MCFRAME_APP_MINIMAL
    user_app_report_ram();
#endif

    // Сторож включается последним: IWDG необратим, остальное должно быть уже готово.
    if (watchdog::Service::instance().start() != Status::Ok) {
        platform_log_line("MCFrame: watchdog start failed");
        return 1;
    }
    // На МКУ не возвращается; на mock start() возвращается, и тик крутим вручную.
    const Status st = sched.start();
    if (st != Status::Ok) {
        platform_log_line("MCFrame: start failed");
        return 1;
    }

#ifndef MCFRAME_TARGET_MCU
    // На хосте переключения контекста нет: крутим тик вручную и отдаём простой
    // супервизору, как idle-задача на МКУ. Нагрузка CPU тут условная (100 %).
    for (uint32_t i = 0; i < 120u; ++i) {
        OsTimer::TickIsr();
        if (i == 20u) power::Supervisor::instance().on_idle();
    }
#if !MCFRAME_APP_MINIMAL
    user_app_report_power();
    user_app_report_watchdog();
    user_app_report_ota();
#endif
    platform_log_line("MCFrame: simulated run finished");
    return 0;
#else
    // На МКУ сюда не возвращаемся; эта петля — защита от возврата.
    for (;;) {
        scheduler::instance().yield();
    }
#endif
}
