// Регрессия G4: RTCv3/TAMP, PWR CR1/CR2, RCC PLLCFGR по G4-раскладке.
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
TampModel g_tamp;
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
    g_core.pwr_lpms_at_wfi = g_pwr.cr1() & PWR_CR1_LPMS;
    g_core.pwr_db_in_stop_at_wfi = (g_pwr.cr1() & PWR_CR_DBP) != 0u;
    g_core.rtc_apb_clock_at_wfi =
        (g_rcc.regs.APB1ENR & RCC_APB1ENR_RTCAPBEN) != 0u;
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
    embed::test::g_scb.set_vtor(0x08000000u);   // как system_stm32g4.c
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
    g_tamp.reset();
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

static void test_g4_wakeup_source() noexcept {
    reset_all();
    g_rtc.set_ssr(255u);   // старт на границе секунды
    g_scb.set_vtor(0x08020000u);
    const uint32_t slept = embed::platform::power_deep_sleep(5000u);
    EXPECT(slept == 5000u, "G4 deep sleep reports actual elapsed ms");
    EXPECT(g_core.deep_wfi_calls == 1u, "G4 enters WFI once");
    EXPECT(!g_core.stuck_in_stop, "G4 wakeup source armed before STOP");
    EXPECT(g_core.wucksel_at_wfi == RTC_CR_WUCKSEL_CK_SPRE,
           "G4 WUCKSEL selects ck_spre before STOP");
    EXPECT(g_core.wutr_at_wfi == 4u, "G4 WUTR holds seconds-1 before STOP");
    EXPECT(g_core.pwr_lpms_at_wfi == PWR_CR1_LPMS_STOP1,
           "G4 enters STOP1 in PWR_CR1.LPMS");
    EXPECT(g_core.pwr_db_in_stop_at_wfi, "G4 DBP set in PWR_CR1");
    EXPECT(g_core.rtc_apb_clock_at_wfi, "G4 RTCAPBEN set before RTC access");
    EXPECT(g_core.wake_irq_enabled_at_wfi, "G4 RTC_WKUP IRQ enabled");
    EXPECT(g_core.wake_exti_enabled_at_wfi, "G4 EXTI20 unmasked");
    EXPECT(g_core.wake_exti_rising_at_wfi,
           "G4 EXTI20 rising edge enabled (RTSR) before STOP");
    EXPECT(RTC_WAKEUP_EXTI_LINE == 20u, "G4 RTC wakeup uses EXTI line 20");
    EXPECT(g_system_init_calls == 0u, "G4 SystemInit not called after STOP");
    EXPECT(g_scb.vtor() == 0x08020000u, "G4 SCB->VTOR preserved across STOP");
    EXPECT(g_rtc.wutf() == 0u, "G4 RTC SR.WUTF cleared after STOP");
    EXPECT(!g_nvic.pending(RTC_WKUP_IRQn), "G4 RTC_WKUP pending cleared after STOP");
    EXPECT((g_rtc.cr() & (RTC_CR_WUTE | RTC_CR_WUTIE)) == 0u,
           "G4 wakeup timer disabled after STOP");
    EXPECT(!g_exti.rising(RTC_WAKEUP_EXTI_LINE),
           "G4 EXTI20 rising edge disabled after STOP");
    EXPECT(!g_exti.enabled(RTC_WAKEUP_EXTI_LINE), "G4 EXTI20 masked after STOP");
    EXPECT(!g_exti.pending(RTC_WAKEUP_EXTI_LINE), "G4 EXTI20 pending cleared after STOP");
    EXPECT(!g_rtc.unlocked(), "G4 RTC write protection restored");
}

static void test_g4_rtc_uses_tamp_backup() noexcept {
    reset_all();
    g_tamp.regs.BKP[0] = 0x4D43u;
    const embed::Status st = embed::stm32f4g4::rtc::backend().init();
    EXPECT(st == embed::Status::Ok, "G4 RTC init reads magic from TAMP BKP0R");
    EXPECT((g_pwr.cr1() & PWR_CR_DBP) != 0u, "G4 DBP set by RTC init");
    EXPECT((g_rcc.regs.APB1ENR & RCC_APB1ENR_RTCAPBEN) != 0u,
           "G4 RTCAPB clock enabled by RTC init");
    EXPECT((g_rcc.bdcr() & RCC_BDCR_RTCEN) != 0u, "G4 RTCEN set for LSE");
    EXPECT(g_rtc.prer() == ((127u << 16) | 255u), "G4 LSE prescaler");
    EXPECT(g_tamp.regs.BKP[0] == 0x4D43u, "G4 TAMP BKP0R preserved");
}

static void test_g4_rtc_uninitialized() noexcept {
    reset_all();
    const embed::Status st = embed::stm32f4g4::rtc::backend().init();
    EXPECT(st == embed::Status::TimeNotSynced,
           "G4 RTC without TAMP magic is not synced");
}

static void test_g4_rtc_read_midnight_consistent() noexcept {
    reset_all();
    g_tamp.regs.BKP[0] = 0x4D43u;
    g_rtc.set_calendar(0x00235959u, 0x24120231u);
    g_rtc.arm_midnight_rollover(0x25010301u);
    uint64_t epoch = 0u;
    const embed::Status st = embed::stm32f4g4::rtc::backend().read(epoch);
    EXPECT(st == embed::Status::Ok, "G4 midnight RTC read succeeds");
    EXPECT(epoch == 1735689600ull,
           "G4 midnight rollover read is coherent (not stale TR/new DR)");
}

static void test_g4_zero_timeout() noexcept {
    reset_all();
    const uint32_t slept = embed::platform::power_deep_sleep(0u);
    EXPECT(slept == 0u, "G4 zero timeout does not sleep");
    EXPECT(g_core.wfi_calls == 0u, "G4 zero timeout does not enter WFI");
    EXPECT(g_core.deep_wfi_calls == 0u, "G4 zero timeout does not enter STOP");
    EXPECT(!g_rtc.wake_enabled(), "G4 zero timeout leaves wakeup timer disabled");
}

static void test_g4_clock_restore_with_hse_pll() noexcept {
    reset_all();
    const uint32_t pllcfgr = 0x24003010u;
    const uint32_t cfgr = RCC_CFGR_SW_PLL | (0x5u << 4) |
                          (0x4u << 8) | (0x4u << 11);
    g_rcc.regs.CR = RCC_CR_HSION | RCC_CR_HSEON | RCC_CR_PLLON;
    g_rcc.regs.PLLCFGR = pllcfgr;
    g_rcc.regs.CFGR = cfgr;
    g_flash.regs.ACR = 0x5u;
    SystemCoreClock = 170000000u;
    g_rtc.set_ssr(255u);

    const uint32_t slept = embed::platform::power_deep_sleep(2000u);
    EXPECT(slept == 2000u, "G4 clock-restore sleep completed");
    EXPECT((g_rcc.cr() & (RCC_CR_HSION | RCC_CR_HSEON | RCC_CR_PLLON)) ==
               (RCC_CR_HSION | RCC_CR_HSEON | RCC_CR_PLLON),
           "G4 HSI/HSE/PLL re-enabled");
    EXPECT((g_rcc.cr() & (RCC_CR_HSIRDY | RCC_CR_HSERDY | RCC_CR_PLLRDY)) ==
               (RCC_CR_HSIRDY | RCC_CR_HSERDY | RCC_CR_PLLRDY),
           "G4 HSI/HSE/PLL ready");
    EXPECT(g_rcc.regs.PLLCFGR == pllcfgr, "G4 PLLCFGR restored");
    EXPECT((g_rcc.cfgr() & RCC_CFGR_SW) == RCC_CFGR_SW_PLL,
           "G4 SW restored to PLL");
    EXPECT((g_rcc.cfgr() & (RCC_CFGR_HPRE | RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2)) ==
               (cfgr & (RCC_CFGR_HPRE | RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2)),
           "G4 bus prescalers restored");
    EXPECT(SystemCoreClock == 170000000u, "G4 SystemCoreClock restored");
}

static void test_g4_rounding_and_non_rtc() noexcept {
    reset_all();
    g_rtc.set_ssr(127u);
    uint32_t slept = embed::platform::power_deep_sleep(1008u);
    EXPECT(g_core.wutr_at_wfi == 1u, "G4 1008 ms programs WUTR=1");
    EXPECT(slept == 1500u, "G4 1008 ms with half-second phase sleeps 1500 ms");

    reset_all();
    g_rtc.set_ssr(255u);
    g_core.wake_without_rtc = true;
    slept = embed::platform::power_deep_sleep(5000u);
    EXPECT(slept == 0u, "G4 non-RTC wakeup reports 0 elapsed time");
    EXPECT(!g_nvic.enabled(RTC_WKUP_IRQn), "G4 non-RTC path disables IRQ");
    EXPECT(!g_exti.enabled(RTC_WAKEUP_EXTI_LINE), "G4 non-RTC path masks EXTI20");
    EXPECT(!g_exti.pending(RTC_WAKEUP_EXTI_LINE), "G4 non-RTC path clears EXTI20");
    EXPECT(!g_exti.rising(RTC_WAKEUP_EXTI_LINE), "G4 non-RTC path clears EXTI20 RTSR");
    EXPECT(g_rtc.wutf() == 0u, "G4 non-RTC path clears WUTF");
    EXPECT((g_rtc.cr() & (RTC_CR_WUTE | RTC_CR_WUTIE)) == 0u,
           "G4 non-RTC path disables wakeup timer");
    EXPECT(!g_rtc.unlocked(), "G4 non-RTC path restores RTC write protection");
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

static void test_g4_rtc_wakeup_handler_and_vectors() noexcept {
    reset_all();
    g_rtc.fire_wakeup();
    g_exti.raise(RTC_WAKEUP_EXTI_LINE);
    RTC_WKUP_IRQHandler();
    EXPECT(g_rtc.wutf() == 0u, "G4 RTC_WKUP handler clears SR.WUTF");
    EXPECT(!g_exti.pending(RTC_WAKEUP_EXTI_LINE),
           "G4 RTC_WKUP handler clears EXTI20 pending");

    const std::string self = __FILE__;
    const std::size_t slash = self.find_last_of('/');
    const std::string root =
        (slash == std::string::npos) ? std::string("../..")
                                      : self.substr(0, slash) + "/../..";
    EXPECT(startup_vector_ok(root + "/src/platforms/stm32g4/startup_stm32g4.s"),
           "G4 vector: IRQ1=PVD, IRQ3=RTC_WKUP, rest aligned");
}

static void test_g4_iwdg_prescaler_selection() noexcept {
    const embed::platform::WatchdogOps& wd = embed::platform::kWatchdogOps;
    EXPECT(wd.closest_timeout_ms(512u) == 512u, "G4 IWDG 512 ms boundary");
    EXPECT(wd.closest_timeout_ms(513u) == 513u, "G4 IWDG 513 ms");
    EXPECT(wd.closest_timeout_ms(5000u) == 5000u, "G4 IWDG 5 s");
    EXPECT(wd.closest_timeout_ms(32768u) == 32768u, "G4 IWDG max timeout");
    EXPECT(wd.closest_timeout_ms(32769u) == 0u, "G4 IWDG above max");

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
    EXPECT(ok, "G4 IWDG exhaustive 1..32769 ms selection");
    reset_all();
}

static void test_g4_reset_cause_flags() noexcept {
    const embed::platform::WatchdogOps& wd = embed::platform::kWatchdogOps;
    reset_all();
    g_rcc.regs.CSR = RCC_CSR_LPWRRSTF;
    uint32_t cause = wd.read_reset_cause();
    EXPECT((cause & static_cast<uint32_t>(embed::platform::ResetCause::LowPower)) != 0u,
           "G4 LPWRRSTF bit 31 -> LowPower");
    EXPECT((g_rcc.csr() & RCC_CSR_RMVF) != 0u, "G4 RMVF is bit 23");
    EXPECT(RCC_CSR_LPWRRSTF == (1u << 31), "G4 LPWRRSTF is bit 31");
    EXPECT(RCC_CSR_RMVF == (1u << 23), "G4 RMVF is bit 23");

    reset_all();
    g_rcc.regs.CSR = RCC_CSR_PORRSTF;   // на G4 bit 27 — BORRSTF
    cause = wd.read_reset_cause();
    EXPECT((cause & static_cast<uint32_t>(embed::platform::ResetCause::PowerOn)) != 0u,
           "G4 BORRSTF bit 27 -> PowerOn");
}

int main() {
    test_g4_wakeup_source();
    test_g4_rtc_uses_tamp_backup();
    test_g4_rtc_uninitialized();
    test_g4_rtc_read_midnight_consistent();
    test_g4_zero_timeout();
    test_g4_clock_restore_with_hse_pll();
    test_g4_rounding_and_non_rtc();
    test_g4_rtc_wakeup_handler_and_vectors();
    test_g4_iwdg_prescaler_selection();
    test_g4_reset_cause_flags();
    if (g_failures != 0) {
        std::printf("%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("stm32m4_power_g4: OK\n");
    return 0;
}
