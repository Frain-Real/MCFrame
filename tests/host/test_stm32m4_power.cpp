// Регрессия deep sleep F4/G4: RTC wakeup 1 Гц (WUCKSEL) -> EXTI22 -> NVIC, снимается после STOP.
#include "stm32m4_regs_fake.hpp"
#include "rtc_m4.hpp"
#include "os/iplatform.hpp"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

extern "C" void RTC_WKUP_IRQHandler(void);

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
    g_core.wake_exti_rising_at_wfi = g_exti.rising(RTC_WAKEUP_EXTI_LINE);
    // STOP переводит ядро на HSI и сбрасывает PLL/HSE.
    g_rcc.regs.CR = RCC_CR_HSION;
    g_rcc.regs.CFGR = 0u;
    g_flash.regs.ACR = 0u;
    SystemCoreClock = 16000000u;
    if (g_core.wake_without_rtc) {
        // Постороннее прерывание вывело ядро из STOP до срабатывания RTC.
    } else if (g_core.wake_timer_configured_at_wfi && g_core.wake_irq_enabled_at_wfi &&
        g_core.wake_exti_enabled_at_wfi && g_core.wake_exti_rising_at_wfi) {
        g_rtc.fire_wakeup();
        g_exti.raise(RTC_WAKEUP_EXTI_LINE);
        g_nvic.raise(RTC_WKUP_IRQn);
        RTC_WKUP_IRQHandler();
    } else {
        g_core.stuck_in_stop = true;
    }
}

}

uint32_t SystemCoreClock = 16000000u;
static uint32_t g_system_init_calls = 0u;
extern "C" void SystemInit(void) {
    ++g_system_init_calls;
    embed::test::g_scb.set_vtor(0x08000000u);   // как system_stm32f4.c
}

namespace embed::platform {
uint32_t power_deep_sleep(uint32_t max_ms) noexcept;
extern WatchdogOps kWatchdogOps;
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
    g_rtc.set_ssr(255u);   // граница секунды: до тика ck_spre ровно 1 с
    g_scb.set_vtor(0x08020000u);
    EXPECT(!g_scb.sleepdeep(), "SLEEPDEEP clear before sleep");
    const uint32_t slept = embed::platform::power_deep_sleep(5000u);
    EXPECT(slept == 5000u, "deep sleep reports actual elapsed ms");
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
    EXPECT(g_core.wake_exti_rising_at_wfi,
           "EXTI line 22 rising edge enabled (RTSR) before STOP");
    EXPECT(RTC_WAKEUP_EXTI_LINE == 22u, "F4 RTC wakeup uses EXTI line 22");
    EXPECT(g_system_init_calls == 0u, "SystemInit not called after STOP");
    EXPECT(g_scb.vtor() == 0x08020000u, "SCB->VTOR preserved across STOP");

    EXPECT(!g_scb.sleepdeep(), "SLEEPDEEP cleared after STOP");
    EXPECT(!g_nvic.enabled(RTC_WKUP_IRQn), "RTC_WKUP IRQ disabled after STOP");
    EXPECT(!g_nvic.pending(RTC_WKUP_IRQn), "RTC_WKUP pending cleared after STOP");
    EXPECT(!g_exti.enabled(RTC_WAKEUP_EXTI_LINE),
           "EXTI line 22 masked after STOP");
    EXPECT(!g_exti.pending(RTC_WAKEUP_EXTI_LINE),
           "EXTI wakeup flag cleared after STOP");
    EXPECT(!g_exti.rising(RTC_WAKEUP_EXTI_LINE),
           "EXTI line 22 rising edge disabled after STOP");
    EXPECT((g_rtc.cr() & (RTC_CR_WUTE | RTC_CR_WUTIE)) == 0u,
           "RTC wakeup timer disabled after STOP");
    EXPECT((g_rtc.isr() & RTC_ISR_WUTF) == 0u,
           "RTC wakeup flag cleared after STOP");
    EXPECT(!g_rtc.unlocked(), "RTC write protection restored after STOP");
}

static void test_one_second_boundary() noexcept {
    reset_all();
    g_rtc.set_ssr(255u);
    const uint32_t slept = embed::platform::power_deep_sleep(1000u);
    EXPECT(slept == 1000u, "1 s deep sleep reports actual elapsed ms");
    EXPECT(!g_core.stuck_in_stop, "1 s wakeup source armed");
    EXPECT(g_core.wutr_at_wfi == 0u, "1 s sleep programs WUTR=0");
}

static void test_clock_restore_with_hse_pll() noexcept {
    reset_all();
    g_rtc.set_ssr(255u);
    const uint32_t pllcfgr = 0x24003010u;
    const uint32_t cfgr = RCC_CFGR_SW_PLL | (0x5u << 4) | (0x4u << 10) | (0x4u << 13);
    const uint32_t acr = 0x5u;
    g_rcc.regs.CR = RCC_CR_HSION | RCC_CR_HSEON | RCC_CR_PLLON;
    g_rcc.regs.PLLCFGR = pllcfgr;
    g_rcc.regs.CFGR = cfgr;
    g_flash.regs.ACR = acr;
    SystemCoreClock = 168000000u;

    const uint32_t slept = embed::platform::power_deep_sleep(2000u);
    EXPECT(slept == 2000u, "clock restore sleep reports actual elapsed ms");
    EXPECT(!g_core.stuck_in_stop, "clock restore wakeup source armed");
    EXPECT((g_rcc.cr() & (RCC_CR_HSION | RCC_CR_HSEON | RCC_CR_PLLON)) ==
               (RCC_CR_HSION | RCC_CR_HSEON | RCC_CR_PLLON),
           "HSI/HSE/PLL re-enabled after STOP");
    EXPECT((g_rcc.cr() & (RCC_CR_HSIRDY | RCC_CR_HSERDY | RCC_CR_PLLRDY)) ==
               (RCC_CR_HSIRDY | RCC_CR_HSERDY | RCC_CR_PLLRDY),
           "HSI/HSE/PLL ready after STOP");
    EXPECT(g_rcc.regs.PLLCFGR == pllcfgr, "PLLCFGR restored");
    EXPECT((g_rcc.cfgr() & RCC_CFGR_SW) == RCC_CFGR_SW_PLL, "SW restored to PLL");
    EXPECT(g_rcc.sws() == RCC_CFGR_SWS_PLL, "SWS reports PLL after restore");
    EXPECT((g_rcc.cfgr() & (RCC_CFGR_HPRE | RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2)) ==
               (cfgr & (RCC_CFGR_HPRE | RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2)),
           "bus prescalers restored");
    EXPECT((g_flash.regs.ACR & FLASH_ACR_LATENCY) == acr,
           "flash latency restored");
    EXPECT(SystemCoreClock == 168000000u, "SystemCoreClock restored");
}

static void test_clock_restore_without_hse() noexcept {
    reset_all();
    g_rtc.set_ssr(255u);
    g_rcc.regs.CR = RCC_CR_HSION | RCC_CR_PLLON;
    g_rcc.regs.PLLCFGR = 0x20003000u;
    g_rcc.regs.CFGR = RCC_CFGR_SW_PLL;
    SystemCoreClock = 80000000u;

    const uint32_t slept = embed::platform::power_deep_sleep(2000u);
    EXPECT(slept == 2000u, "PLL-from-HSI sleep reports actual elapsed ms");
    EXPECT((g_rcc.cr() & RCC_CR_HSEON) == 0u, "HSE stays disabled if it was off");
    EXPECT((g_rcc.cr() & (RCC_CR_HSION | RCC_CR_PLLON)) ==
               (RCC_CR_HSION | RCC_CR_PLLON),
           "HSI+PLL re-enabled after STOP");
    EXPECT(g_rcc.sws() == RCC_CFGR_SWS_PLL, "SWS reports PLL after restore");
    EXPECT(SystemCoreClock == 80000000u, "SystemCoreClock restored without HSE");
}

static void test_rtc_lse_prescaler() noexcept {
    reset_all();
    g_rtc.regs.BKP[0] = 0x4D43u;
    const embed::Status st = embed::stm32f4g4::rtc::backend().init();
    EXPECT(st == embed::Status::Ok, "LSE RTC init succeeds");
    EXPECT((g_rcc.bdcr() & RCC_BDCR_RTCSEL) == (1u << 8),
           "RTC source selected as LSE");
    EXPECT(g_rtc.prer() == ((127u << 16) | 255u),
           "LSE prescaler is 32768 Hz (128*256)");
    EXPECT((g_rcc.bdcr() & RCC_BDCR_RTCEN) != 0u, "RTCEN set for LSE");
}

static void test_rtc_lsi_prescaler() noexcept {
    reset_all();
    g_rcc.lse_present = false;
    g_rtc.regs.BKP[0] = 0x4D43u;
    const embed::Status st = embed::stm32f4g4::rtc::backend().init();
    EXPECT(st == embed::Status::Ok, "LSI RTC init succeeds");
    EXPECT((g_rcc.csr() & (RCC_CSR_LSION | RCC_CSR_LSIRDY)) ==
               (RCC_CSR_LSION | RCC_CSR_LSIRDY),
           "LSI started after LSE failure");
    EXPECT((g_rcc.bdcr() & RCC_BDCR_RTCSEL) == (2u << 8),
           "RTC source selected as LSI");
    EXPECT(g_rtc.prer() == ((124u << 16) | 255u),
           "LSI prescaler is 32000 Hz (125*256)");
    EXPECT((g_rcc.bdcr() & RCC_BDCR_RTCEN) != 0u, "RTCEN set for LSI");
}

static void test_rtc_hse_source_rejected() noexcept {
    reset_all();
    g_rcc.regs.BDCR = (3u << 8);
    const embed::Status st = embed::stm32f4g4::rtc::backend().init();
    EXPECT(st == embed::Status::HardwareError, "HSE RTC source is unsupported");
    EXPECT((g_rcc.bdcr() & RCC_BDCR_RTCEN) == 0u,
           "RTCEN stays clear for unsupported HSE source");
}

static void test_rtc_read_midnight_consistent() noexcept {
    reset_all();
    g_rtc.regs.BKP[0] = 0x4D43u;
    // 2024-12-31 23:59:59 (вторник). Переход на 2025-01-01 (среда).
    g_rtc.set_calendar(0x00235959u, 0x24120231u);
    g_rtc.arm_midnight_rollover(0x25010301u);
    uint64_t epoch = 0u;
    const embed::Status st = embed::stm32f4g4::rtc::backend().read(epoch);
    EXPECT(st == embed::Status::Ok, "midnight RTC read succeeds");
    EXPECT(epoch == 1735689600ull,
           "midnight rollover yields coherent 2025-01-01 00:00:00, not stale TR");
}

static void test_zero_timeout() noexcept {
    reset_all();
    const uint32_t slept = embed::platform::power_deep_sleep(0u);
    EXPECT(slept == 0u, "zero timeout does not sleep");
    EXPECT(g_core.wfi_calls == 0u, "zero timeout does not enter WFI");
    EXPECT(g_core.deep_wfi_calls == 0u, "zero timeout does not enter STOP");
    EXPECT(!g_rtc.wake_enabled(), "zero timeout leaves wakeup timer disabled");
}

static void test_wakeup_timer_rounding() noexcept {
    // 1008 мс -> secs=2 -> WUTR=1; фактический сон зависит от фазы SSR.
    reset_all();
    g_rtc.set_ssr(127u);   // до границы ck_spre 500 мс
    uint32_t slept = embed::platform::power_deep_sleep(1008u);
    EXPECT(g_core.wutr_at_wfi == 1u, "1008 ms programs WUTR=1");
    EXPECT(slept == 1500u, "1008 ms with half-second phase sleeps 1500 ms");

    reset_all();
    g_rtc.set_ssr(255u);   // старт у границы: сон 2 с при запросе 1008 мс
    slept = embed::platform::power_deep_sleep(1008u);
    EXPECT(slept == 2000u, "1008 ms near boundary sleeps 2000 ms");
    EXPECT(slept > 1008u, "reported time can exceed requested due to rounding");

    reset_all();
    g_rtc.set_ssr(0u);     // тик через 1/256 с: сон 1.004 с
    slept = embed::platform::power_deep_sleep(1008u);
    EXPECT(slept == 1004u, "1008 ms just before boundary sleeps 1004 ms");
}

static void test_non_rtc_wakeup() noexcept {
    reset_all();
    g_rtc.set_ssr(255u);
    g_core.wake_without_rtc = true;
    const uint32_t slept = embed::platform::power_deep_sleep(5000u);
    EXPECT(slept == 0u, "non-RTC wakeup reports 0 elapsed time");
    EXPECT(!g_core.stuck_in_stop, "non-RTC wakeup still armed sources");
    EXPECT(!g_nvic.enabled(RTC_WKUP_IRQn), "non-RTC path disables RTC_WKUP IRQ");
    EXPECT(!g_exti.enabled(RTC_WAKEUP_EXTI_LINE), "non-RTC path masks EXTI22");
    EXPECT(!g_exti.pending(RTC_WAKEUP_EXTI_LINE), "non-RTC path clears EXTI22");
    EXPECT(!g_exti.rising(RTC_WAKEUP_EXTI_LINE), "non-RTC path clears EXTI22 RTSR");
    EXPECT((g_rtc.cr() & (RTC_CR_WUTE | RTC_CR_WUTIE)) == 0u,
           "non-RTC path disables wakeup timer");
    EXPECT((g_rtc.isr() & RTC_ISR_WUTF) == 0u, "non-RTC path clears WUTF");
    EXPECT(!g_rtc.unlocked(), "non-RTC path restores RTC write protection");
}

static bool startup_vector_ok(const std::string& path) {
    std::ifstream in(path);
    if (!in.good()) return false;
    const std::string src((std::istreambuf_iterator<char>(in)),
                          std::istreambuf_iterator<char>());
    const std::size_t systick = src.find(".word SysTick_Handler");
    if (systick == std::string::npos) return false;
    std::vector<std::string> words;
    std::size_t pos = src.find('\n', systick);
    while (pos != std::string::npos && words.size() < 7u) {
        std::size_t end = src.find('\n', pos + 1);
        if (end == std::string::npos) end = src.size();
        std::string line = src.substr(pos + 1, end - pos - 1);
        pos = end;
        const std::size_t comment = line.find_first_of("@;");
        if (comment != std::string::npos) line.resize(comment);
        const std::size_t w = line.find(".word");
        if (w == std::string::npos) continue;
        std::string name = line.substr(w + 5);
        const std::size_t first = name.find_first_not_of(" \t\r");
        if (first == std::string::npos) continue;
        const std::size_t last = name.find_last_not_of(" \t\r");
        words.push_back(name.substr(first, last - first + 1));
    }
    const char* const expected[7] = {
        "Default_Handler", "PVD_IRQHandler", "Default_Handler",
        "RTC_WKUP_IRQHandler", "Default_Handler", "Default_Handler",
        "EXTI0_IRQHandler",
    };
    if (words.size() != 7u) return false;
    for (std::size_t i = 0; i < 7u; ++i) {
        if (words[i] != expected[i]) return false;
    }
    return src.find(".weak RTC_WKUP_IRQHandler") != std::string::npos &&
           src.find(".thumb_set RTC_WKUP_IRQHandler, Default_Handler") !=
               std::string::npos;
}

static void test_rtc_wakeup_handler_and_vectors() noexcept {
    reset_all();
    g_rtc.fire_wakeup();
    g_exti.raise(RTC_WAKEUP_EXTI_LINE);
    RTC_WKUP_IRQHandler();
    EXPECT(g_rtc.wutf() == 0u, "RTC_WKUP handler clears RTC WUTF");
    EXPECT(!g_exti.pending(RTC_WAKEUP_EXTI_LINE),
           "RTC_WKUP handler clears EXTI22 pending");

    const std::string self = __FILE__;
    const std::size_t slash = self.find_last_of('/');
    const std::string root =
        (slash == std::string::npos) ? std::string("../..")
                                      : self.substr(0, slash) + "/../..";
    EXPECT(startup_vector_ok(root + "/src/platforms/stm32f4/startup_stm32f4.s"),
           "F4 vector: IRQ1=PVD, IRQ3=RTC_WKUP, rest aligned");
}

static void test_iwdg_prescaler_selection() noexcept {
    const embed::platform::WatchdogOps& wd = embed::platform::kWatchdogOps;
    EXPECT(wd.closest_timeout_ms(0u) == 0u, "IWDG 0 ms unsupported");
    EXPECT(wd.closest_timeout_ms(512u) == 512u, "IWDG 512 ms boundary");
    EXPECT(wd.closest_timeout_ms(513u) == 513u, "IWDG 513 ms moves to next prescaler");
    EXPECT(wd.closest_timeout_ms(32768u) == 32768u, "IWDG max timeout 32.768 s");
    EXPECT(wd.closest_timeout_ms(32769u) == 0u, "IWDG above max unsupported");

    struct Case { uint32_t ms; uint32_t pr; uint32_t rlr; };
    const Case cases[] = {
        {512u, 0u, 4095u},       // /4
        {513u, 1u, 2051u},       // /8
        {1000u, 1u, 3999u},      // /8
        {5000u, 4u, 2499u},      // /64: старый индекс как PR давал /16
        {32768u, 6u, 4095u},     // /256
    };
    for (const Case& c : cases) {
        g_iwdg.reset();
        EXPECT(wd.start(c.ms), "IWDG start succeeds");
        EXPECT(g_iwdg.pr == c.pr, "IWDG PR is prescaler code, not array index");
        EXPECT(g_iwdg.rlr == c.rlr, "IWDG RLR rounds up to full tick");
        EXPECT(g_iwdg.kr == 0xCCCCu, "IWDG started");
    }

    bool ok = true;
    for (uint32_t ms = 1u; ms <= 32769u && ok; ++ms) {
        uint32_t exp_pr = 0u, exp_rlr = 0u;
        bool found = false;
        for (uint32_t pr = 0u; pr < 7u; ++pr) {
            const uint64_t div = 4ull << pr;
            const uint64_t ticks =
                (static_cast<uint64_t>(ms) * 32000u + 1000ull * div - 1ull) / (1000ull * div);
            if (ticks == 0u || ticks > 4096u) continue;
            exp_pr = pr;
            exp_rlr = static_cast<uint32_t>(ticks - 1u);
            found = true;
            break;
        }
        if (!found) {
            ok = (wd.closest_timeout_ms(ms) == 0u) && !wd.start(ms);
            continue;
        }
        const uint32_t closest = wd.closest_timeout_ms(ms);
        const uint64_t actual =
            (static_cast<uint64_t>(exp_rlr + 1u) * (4ull << exp_pr) * 1000ull) / 32000u;
        ok = (closest == actual) && (closest >= ms);
        g_iwdg.reset();
        ok = ok && wd.start(ms) && (g_iwdg.pr == exp_pr) && (g_iwdg.rlr == exp_rlr);
    }
    EXPECT(ok, "IWDG exhaustive 1..32769 ms selection");
    reset_all();
}

static void test_reset_cause_flags() noexcept {
    const embed::platform::WatchdogOps& wd = embed::platform::kWatchdogOps;
    reset_all();
    g_rcc.regs.CSR = RCC_CSR_LPWRRSTF;
    uint32_t cause = wd.read_reset_cause();
    EXPECT((cause & static_cast<uint32_t>(embed::platform::ResetCause::LowPower)) != 0u,
           "F4 LPWRRSTF bit 31 -> LowPower");
    EXPECT((g_rcc.csr() & RCC_CSR_RMVF) != 0u, "F4 RMVF is bit 24");
    EXPECT(RCC_CSR_LPWRRSTF == (1u << 31), "F4 LPWRRSTF is bit 31");
    EXPECT(RCC_CSR_RMVF == (1u << 24), "F4 RMVF is bit 24");

    reset_all();
    g_rcc.regs.CSR = RCC_CSR_IWDGRSTF;
    cause = wd.read_reset_cause();
    EXPECT((cause & static_cast<uint32_t>(
                        embed::platform::ResetCause::IndependentWatchdog)) != 0u,
           "F4 IWDGRSTF -> IndependentWatchdog");
}

int main() {
    test_wakeup_source_1hz();
    test_one_second_boundary();
    test_clock_restore_with_hse_pll();
    test_clock_restore_without_hse();
    test_rtc_lse_prescaler();
    test_rtc_lsi_prescaler();
    test_rtc_hse_source_rejected();
    test_rtc_read_midnight_consistent();
    test_zero_timeout();
    test_wakeup_timer_rounding();
    test_non_rtc_wakeup();
    test_rtc_wakeup_handler_and_vectors();
    test_iwdg_prescaler_selection();
    test_reset_cause_flags();
    if (g_failures != 0) {
        std::printf("%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("stm32m4_power: OK\n");
    return 0;
}
