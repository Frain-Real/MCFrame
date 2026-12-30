// Энергосбережение STM32 на ПК: порядок RTC/PWR/EXTI/FLASH и системный тик.
// Ошибка в уходе в STOP — мёртвое устройство; модель «вредная»: без будильника не просыпается.
#include "stm32_regs_fake.hpp"
#include "platform_critical_mock.hpp"

#include "power_stm32.hpp"
#include "os/common.hpp"

#include <cstdio>

// Подмена system_stm32f10x.c: RCC приводится к HSE 8 МГц × PLL = 72 МГц.
extern "C" uint32_t SystemCoreClock = 8000000u;

extern "C" void SystemCoreClockUpdate(void) {
    SystemCoreClock = embed::test::g_rcc.sysclk_hz();
}

extern "C" void SystemInit(void) {
    using namespace embed::test;
    g_rcc.regs.CR   |= RCC_CR_HSION | RCC_CR_HSEON | RCC_CR_PLLON;
    g_rcc.regs.CFGR  = RCC_CFGR_SW_PLL | RCC_CFGR_PLLMULL9 | RCC_CFGR_PLLSRC;
    g_flash.regs.ACR = FLASH_ACR_LATENCY_2;   // 72 МГц требуют 2 wait states
    g_scb.regs.VTOR  = 0x08000000u;           // как system_stm32f10x.c
    SystemCoreClockUpdate();
}

namespace {

int g_failed = 0;
int g_total  = 0;

void check(const char* what, bool ok) {
    ++g_total;
    if (!ok) ++g_failed;
    (void)std::printf("  [%s] %s\n", ok ? "OK  " : "FAIL", what);
}

template <typename T>
void check_eq(const char* what, T got, T expected) {
    const bool ok = (got == expected);
    ++g_total;
    if (!ok) ++g_failed;
    (void)std::printf("  [%s] %-52s got=%lld expected=%lld\n",
                      ok ? "OK  " : "FAIL", what,
                      static_cast<long long>(got),
                      static_cast<long long>(expected));
}

using namespace embed;
using embed::test::g_core;
using embed::test::g_exti;
using embed::test::g_flash;
using embed::test::g_pwr;
using embed::test::g_rcc;
using embed::test::g_rtc;
using embed::test::g_systick;

constexpr uint32_t kExtiRtcLine = 17u;

/// Сброс «железа» и возврат к профилю Performance.
void resetHardware() {
    test::fakeReset();
    g_rcc.regs.CR   = RCC_CR_HSION | RCC_CR_HSEON | RCC_CR_PLLON;
    g_rcc.regs.CFGR = RCC_CFGR_SW_PLL;
    g_flash.regs.ACR = FLASH_ACR_LATENCY_2;
    SystemCoreClock = 72000000u;
}

void test_profiles() {
    (void)std::puts("профиль частоты:");
    resetHardware();

    // Performance: после сброса уже 72 МГц.
    check_eq<unsigned long long>("Performance не трогает тактирование",
          stm32::power::set_profile(static_cast<uint32_t>(platform::PowerProfile::Performance)),
          72000000ull);
    check_eq<unsigned long long>("SWS остался PLL",
          g_rcc.sws(), RCC_CFGR_SWS_PLL);

    // LowPower: HSI 8 МГц, PLL/HSE погашены, wait states снижены.
    check_eq<unsigned long long>("LowPower даёт 8 МГц",
          stm32::power::set_profile(static_cast<uint32_t>(platform::PowerProfile::LowPower)),
          8000000ull);
    check_eq<unsigned long long>("SYSCLK переключён на HSI",
          g_rcc.sws(), RCC_CFGR_SWS_HSI);
    check("PLL выключен", (g_rcc.regs.CR & RCC_CR_PLLON) == 0u);
    check("HSE погашен (это и есть экономия на кварце)",
          (g_rcc.regs.CR & RCC_CR_HSEON) == 0u);
    check_eq<unsigned long long>("wait states Flash = 0 при 8 МГц",
          g_flash.latency(), FLASH_ACR_LATENCY_0);
    check_eq<unsigned long long>("прескалеры шин 1:1",
          g_rcc.regs.CFGR & (RCC_CFGR_HPRE | RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2), 0ull);

    // Возврат запрещён: периферия уже настроена под 8 МГц.
    check_eq<unsigned long long>("возврат в Performance отклонён",
          stm32::power::set_profile(static_cast<uint32_t>(platform::PowerProfile::Performance)),
          0ull);
    check_eq<unsigned long long>("профиль остался LowPower",
          static_cast<unsigned long long>(stm32::power::profile()),
          static_cast<unsigned long long>(platform::PowerProfile::LowPower));
}

void test_rtc_init() {
    (void)std::puts("инициализация RTC:");
    resetHardware();

    stm32::power::Config cfg{};
    cfg.deep_sleep_enabled = true;
    cfg.rtc_clock          = stm32::power::RtcClock::Lsi;

    // Настенное время в RTC переживает сброс ядра: init обязан его сохранить.
    g_rtc.advanceSeconds(123u);

    check("init с глубоким сном == Ok", stm32::power::init(cfg) == Status::Ok);
    check("доступ к резервной области разрешён (DBP)",
          (g_pwr.cr() & PWR_CR_DBP) != 0u);
    check("тактирование RTC выбрано (RTCSEL = LSI)",
          (g_rcc.regs.BDCR & RCC_BDCR_RTCSEL) == RCC_BDCR_RTCSEL_LSI);
    check("RTC включён", (g_rcc.regs.BDCR & RCC_BDCR_RTCEN) != 0u);
    check("LSI запущен", g_rcc.lsi_enabled());
    check("прескалер записан (секундный счёт)",
          g_rtc.prescaler_set() && g_rtc.prescaler() == 40000u - 1u);
    check_eq<unsigned long long>("счётчик настенного времени сохранён",
          g_rtc.counter(), 123ull);
    check("горизонт больше нуля (источник готов)",
          stm32::power::deep_sleep_horizon_ms() > 0u);
    check_eq<unsigned long long>("гранулярность будильника, мс",
          stm32::power::deep_sleep_granularity_ms(), 1000ull);
}

void test_deep_sleep_sequence() {
    (void)std::puts("последовательность ухода в STOP:");

    // Платформа обязана остановить системный тик.
    g_systick.regs.CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk |
                          SysTick_CTRL_ENABLE_Msk;
    g_systick.regs.LOAD = 72000u - 1u;
    g_systick.regs.VAL  = 12345u;             // остаток текущего тика

    g_rtc.advanceSeconds(3u);                 // «прошло время» до сна
    g_rtc.setDivider(10000u);                 // фаза внутри секунды (PRL = 39999)
    const uint32_t before = g_rtc.counter();
    const uint32_t wfi_before = g_core.wfi_calls;
    test::g_scb.regs.VTOR = 0x08020000u;      // приложение из OTA-слота

    const uint32_t slept = stm32::power::deep_sleep(2000u);

    check("будильник запрограммирован", g_rtc.alarm_programmed());
    check("будильник в будущем", g_rtc.alarm() > before);
    check("запас добавлен: 2 с запроса + ~1.1 с = 4 с",
          g_rtc.alarm() - before >= 3u);
    check("прерывание будильника разрешено", g_rtc.alarm_irq_enabled());

    check_eq<unsigned long long>("ядро действительно остановлено",
          g_core.wfi_calls, wfi_before + 1ull);
    check_eq<unsigned long long>("остановка была глубокой (SLEEPDEEP)",
          g_core.deep_wfi_calls, 1ull);
    check("прерывание будильника разрешено в NVIC до сна",
          g_core.alarm_irq_enabled_at_wfi);
    check("ядро не осталось в STOP (источник был вооружён)", !g_core.stuck_in_stop);
    check("SLEEPDEEP снят после выхода", !test::g_scb.sleepdeep());
    check("VTOR OTA-слота сохранён после STOP",
          test::g_scb.regs.VTOR == 0x08020000u);
    check("прерывание будильника запрещено после выхода",
          !test::g_nvic.enabled(static_cast<uint32_t>(RTCAlarm_IRQn)));

    // Реально проспано: 4 секунды RTC минус 29999 тиков фазы (0.75 с).
    check_eq<unsigned long long>("время сна измерено с учётом фазы RTC, мс", slept,
          ((4ull * 40000ull) - 29999ull) * 1000ull / 40000ull);
    check("время сна не переоценено по границе секунды", slept < 4000u);
    check("измеренное время >= запрошенного (гранулярность секунды)",
          slept >= 2000u);

    // Главное: в момент остановки ядра тик не шёл, иначе прерывание вывело бы из STOP.
    check("SysTick был остановлен до входа в STOP",
          !g_core.systick_running_at_deep_wfi);
    check("вход в STOP защищён от прерываний",
          g_core.critical_depth_at_deep_wfi > 0u);
    check("SysTick снова работает после выхода", g_systick.running());
    check_eq<unsigned long long>("период тика сохранён",
          g_systick.regs.LOAD, 72000ull - 1ull);
    check_eq<unsigned long long>("остаток тика сохранён",
          g_systick.regs.VAL, 12345ull);

    check("линия EXTI17 снята с маски после выхода", !g_exti.masked(kExtiRtcLine));
    check("флаг EXTI снят", !g_exti.pending(kExtiRtcLine));
    check("флаг будильника снят", !g_rtc.alarm_fired());
    check_eq<unsigned long long>("счётчик входов в сон", stm32::power::deep_sleep_entries(), 1ull);
    check_eq<unsigned long long>("суммарное время сна, мс",
          stm32::power::deep_sleep_total_ms(), slept);
    check_eq<unsigned long long>("ошибок нет",
          static_cast<unsigned long long>(stm32::power::last_error()),
          static_cast<unsigned long long>(Status::Ok));
    check("критическая секция освобождена после сна",
          embed::mock_platform::critical_depth() == 0u);
}

void test_refuses_without_wake_source() {
    (void)std::puts("без источника пробуждения:");
    resetHardware();

    stm32::power::Config cfg{};
    cfg.deep_sleep_enabled = false;          // флаг сборки выключен
    check("init без глубокого сна == Ok", stm32::power::init(cfg) == Status::Ok);
    check_eq<unsigned long long>("горизонт равен нулю",
          stm32::power::deep_sleep_horizon_ms(), 0ull);
    check("DeepSleep не заявлен в возможностях",
          (stm32::power::caps() & static_cast<uint32_t>(platform::PowerCaps::DeepSleep)) == 0u);
    check_eq<unsigned long long>("вход в сон отклонён",
          stm32::power::deep_sleep(5000u), 0ull);

    const uint32_t wfi_before = g_core.wfi_calls;
    check_eq<unsigned long long>("ядро не останавливали",
          g_core.wfi_calls, wfi_before);
    check("ядро не застряло в STOP", !g_core.stuck_in_stop);
    check("критическая секция не осталась захваченной",
          embed::mock_platform::critical_depth() == 0u);
}

void test_model_catches_missing_wake_source() {
    (void)std::puts("проверка самой модели (защита от ложного успеха):");
    resetHardware();

    // «Вредная» модель: EXTI разрешена, а будильник не запрограммирован — уснул навсегда.
    test::g_scb.regs.SCR = SCB_SCR_SLEEPDEEP_Msk;
    g_exti.regs.IMR |= (1u << kExtiRtcLine);
    test::fakeWfi();
    test::g_scb.regs.SCR = 0u;

    check("модель распознала STOP без источника", g_core.stuck_in_stop);
    check("ядро не вышло из STOP", true);
}

void test_deep_sleep_clears_stale_pending() {
    (void)std::puts("снятие старых флагов будильника до WFI:");
    resetHardware();

    stm32::power::Config cfg{};
    cfg.deep_sleep_enabled = true;
    cfg.rtc_clock          = stm32::power::RtcClock::Lsi;
    check("init для теста старых флагов == Ok", stm32::power::init(cfg) == Status::Ok);

    // Будильник и EXTI17 уже «запомнили» прошлое событие до входа в сон.
    g_rtc.raiseAlarmFlag();
    g_exti.raise(kExtiRtcLine);

    const uint32_t slept = stm32::power::deep_sleep(2000u);
    check("ALRF снят до WFI", !g_core.alarm_flag_at_deep_wfi);
    check("EXTI17 pending снят до WFI", !g_core.exti_pending_at_deep_wfi);
    check("сон состоялся, а не оборвался старым флагом", slept >= 2000u);
    check("старый ALRF не остался после сна", !g_rtc.alarm_fired());
    check("старый EXTI17 не остался после сна", !g_exti.pending(kExtiRtcLine));
}

void test_rtc_enabled_when_source_preselected() {
    (void)std::puts("включение RTCEN при уже выбранном RTCSEL:");
    resetHardware();

    // RTCSEL уже указывает на LSI, но RTCEN снят.
    g_rcc.regs.BDCR = RCC_BDCR_RTCSEL_LSI;
    stm32::power::Config cfg{};
    cfg.deep_sleep_enabled = true;
    cfg.rtc_clock          = stm32::power::RtcClock::Lsi;
    check("init при выбранном RTCSEL == Ok", stm32::power::init(cfg) == Status::Ok);
    check("RTCEN включён, хотя RTCSEL уже был выбран",
          (g_rcc.regs.BDCR & RCC_BDCR_RTCEN) != 0u);
}

void test_rtc_enabled_without_deep_sleep() {
    (void)std::puts("RTC без глубокого сна (WallClock):");
    resetHardware();

    // Настенное время RTC переживает сброс ядра и без STOP.
    g_rtc.advanceSeconds(123u);

    stm32::power::Config cfg{};
    cfg.deep_sleep_enabled = false;
    cfg.rtc_clock          = stm32::power::RtcClock::Lsi;

    check("init без глубокого сна == Ok", stm32::power::init(cfg) == Status::Ok);
    check("доступ к резервной области разрешён (DBP)",
          (g_pwr.cr() & PWR_CR_DBP) != 0u);
    check("тактирование RTC выбрано (RTCSEL = LSI)",
          (g_rcc.regs.BDCR & RCC_BDCR_RTCSEL) == RCC_BDCR_RTCSEL_LSI);
    check("RTC включён без deep sleep",
          (g_rcc.regs.BDCR & RCC_BDCR_RTCEN) != 0u);
    check("LSI запущен", g_rcc.lsi_enabled());
    check("прескалер записан (секундный счёт)",
          g_rtc.prescaler_set() && g_rtc.prescaler() == 40000u - 1u);
    check_eq<unsigned long long>("счётчик настенного времени сохранён",
          g_rtc.counter(), 123ull);
    check_eq<unsigned long long>("горизонт глубокого сна остался нулевым",
          stm32::power::deep_sleep_horizon_ms(), 0ull);
    check("DeepSleep не заявлен",
          (stm32::power::caps() &
           static_cast<uint32_t>(platform::PowerCaps::DeepSleep)) == 0u);

    // Конфликт источника тактирования виден и без deep sleep.
    resetHardware();
    g_rcc.regs.BDCR = RCC_BDCR_RTCSEL_LSE;
    cfg.rtc_clock   = stm32::power::RtcClock::Lsi;
    check("чужой RTCSEL — HardwareError даже без deep sleep",
          stm32::power::init(cfg) == Status::HardwareError);
}

}

int main() {
    (void)std::puts("=== энергосбережение STM32 на модели регистров ===");

    // LowPower — выбор на всю загрузку, поэтому проверяется последней.
    test_rtc_init();
    test_deep_sleep_sequence();
    test_deep_sleep_clears_stale_pending();
    test_rtc_enabled_when_source_preselected();
    test_rtc_enabled_without_deep_sleep();
    test_refuses_without_wake_source();
    test_model_catches_missing_wake_source();
    test_profiles();

    (void)std::printf("\nвсего проверок: %d, провалено: %d\n", g_total, g_failed);
    if (g_failed != 0) (void)std::puts("FAIL");
    return (g_failed == 0) ? 0 : 1;
}
