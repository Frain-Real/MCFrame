// tests/host/test_stm32m4_power.cpp
// ---------------------------------------------------------------------------
// Регрессия deep sleep STM32F4/G4. Собирается настоящий power_m4.cpp с
// моделью регистров: проверяется, что RTC wakeup настроен на 1 Гц (WUCKSEL),
// проходит через EXTI line 22 и NVIC, а после STOP снят.
// ---------------------------------------------------------------------------
#include "stm32m4_regs_fake.hpp"
#include "rtc_m4.hpp"

#include <cstdint>
#include <cstdio>

namespace embed::test {

RtcModel g_rtc;
RccModel g_rcc;
PwrModel g_pwr;
ExtiModel g_exti;
NvicModel g_nvic;
ScbModel g_scb;
FlashModel g_flash;
IwdgModel g_iwdg;
CoreModel g_core;

void fakeDsb() noexcept { ++g_core.dsb_calls; }

void fakeWfi() noexcept {
    if (!g_scb.sleepdeep()) {
        ++g_core.wfi_calls;
        return;
    }
    ++g_core.deep_wfi_calls;
    g_core.wucksel_at_wfi = g_rtc.wucksel();
    g_core.wutr_at_wfi = g_rtc.wutr();
    g_core.wake_timer_configured_at_wfi =
        ((g_rtc.cr() & RTC_CR_WUTE) != 0u) &&
        ((g_rtc.cr() & RTC_CR_WUTIE) != 0u) &&
        (g_rtc.wucksel() == RTC_CR_WUCKSEL_CK_SPRE);
    g_core.wake_irq_enabled_at_wfi = g_nvic.enabled(RTC_WKUP_IRQn);
    g_core.wake_exti_enabled_at_wfi = g_exti.enabled(RTC_WAKEUP_EXTI_LINE);
    if (g_core.wake_timer_configured_at_wfi && g_core.wake_irq_enabled_at_wfi &&
        g_core.wake_exti_enabled_at_wfi) {
        g_rtc.fire_wakeup();
        g_exti.raise(RTC_WAKEUP_EXTI_LINE);
    } else {
        g_core.stuck_in_stop = true;
    }
}

} // namespace embed::test

extern "C" uint32_t SystemCoreClock = 16000000u;
static uint32_t g_system_init_calls = 0u;
extern "C" void SystemInit(void) { ++g_system_init_calls; }

namespace embed::platform {
uint32_t power_deep_sleep(uint32_t max_ms) noexcept;
}

using namespace embed::test;

static int g_failures = 0;
#define EXPECT(cond, what) do { \
    if (!(cond)) { std::printf("FAIL: %s\n", what); ++g_failures; } \
} while (0)

static void reset_all() noexcept {
    g_rtc.reset();
    g_rcc.reset();
    g_pwr.reset();
    g_exti.reset();
    g_nvic.reset();
    g_scb.reset();
    g_flash.reset();
    g_iwdg.reset();
    g_core.reset();
    g_system_init_calls = 0u;
    SystemCoreClock = 16000000u;
}

static void test_wakeup_source_1hz() noexcept {
    reset_all();
    EXPECT(!g_scb.sleepdeep(), "SLEEPDEEP clear before sleep");
    const uint32_t slept = embed::platform::power_deep_sleep(5000u);
    EXPECT(slept == 5000u, "deep sleep reports requested ms");
    EXPECT(g_core.deep_wfi_calls == 1u, "deep sleep entered WFI once");
    EXPECT(!g_core.stuck_in_stop, "wakeup source armed before STOP");
    EXPECT(g_core.wucksel_at_wfi == RTC_CR_WUCKSEL_CK_SPRE,
           "WUCKSEL selects ck_spre before STOP");
    EXPECT(g_core.wutr_at_wfi == 4u, "WUTR holds seconds-1 before STOP");
    EXPECT(g_core.wake_timer_configured_at_wfi,
           "RTC wakeup timer enabled with WUTIE before STOP");
    EXPECT(g_core.wake_irq_enabled_at_wfi,
           "NVIC RTC_WKUP IRQ enabled before STOP");
    EXPECT(g_core.wake_exti_enabled_at_wfi,
           "EXTI line 22 unmasked before STOP");
    EXPECT(g_system_init_calls == 1u, "SystemInit called after STOP");

    EXPECT(!g_scb.sleepdeep(), "SLEEPDEEP cleared after STOP");
    EXPECT(!g_nvic.enabled(RTC_WKUP_IRQn), "RTC_WKUP IRQ disabled after STOP");
    EXPECT(!g_exti.enabled(RTC_WAKEUP_EXTI_LINE),
           "EXTI line 22 masked after STOP");
    EXPECT(!g_exti.pending(RTC_WAKEUP_EXTI_LINE),
           "EXTI wakeup flag cleared after STOP");
    EXPECT((g_rtc.cr() & (RTC_CR_WUTE | RTC_CR_WUTIE)) == 0u,
           "RTC wakeup timer disabled after STOP");
    EXPECT((g_rtc.isr() & RTC_ISR_WUTF) == 0u,
           "RTC wakeup flag cleared after STOP");
    EXPECT(!g_rtc.unlocked(), "RTC write protection restored after STOP");
}

static void test_one_second_boundary() noexcept {
    reset_all();
    const uint32_t slept = embed::platform::power_deep_sleep(1000u);
    EXPECT(slept == 1000u, "1 s deep sleep reports requested ms");
    EXPECT(!g_core.stuck_in_stop, "1 s wakeup source armed");
    EXPECT(g_core.wutr_at_wfi == 0u, "1 s sleep programs WUTR=0");
}

int main() {
    test_wakeup_source_1hz();
    test_one_second_boundary();
    if (g_failures != 0) {
        std::printf("%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("stm32m4_power: OK\n");
    return 0;
}
