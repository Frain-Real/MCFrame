// platforms/stm32f4g4/power_m4.cpp
// F4/G4: STOP + RTC wakeup и IWDG. Подключается ТОЛЬКО приложением, чтобы
// 16-КБ загрузчик не тянул лишний код.
#include "../../os/iplatform.hpp"
#include "../../arch/armv7m/arch.hpp"
#include "stm32m4_min.h"
#include "rtc_m4.hpp"

namespace {
/// Обработчик RTC_WKUP снимает WUTF раньше, чем продолжит power_deep_sleep,
/// поэтому источник пробуждения запоминаем здесь до выхода из STOP.
volatile bool g_rtc_wakeup_irq = false;
}

namespace embed::platform {

// ── Энергосбережение F4/G4: STOP + RTC wakeup ────────────────────────────────
uint32_t power_caps() noexcept {
    return static_cast<uint32_t>(PowerCaps::Sleep) |
           static_cast<uint32_t>(PowerCaps::DeepSleep);
}
uint32_t power_sysclk() noexcept { return SystemCoreClock; }
uint32_t power_profile(uint32_t profile) noexcept { return profile; }
uint32_t power_horizon() noexcept {
    // RTC wakeup timer работает в STOP; гарантируем не меньше 1 часа.
    return (MCFRAME_RCC_BDCR & (1u << 15)) != 0u ? 3600000u : 0u;
}
uint32_t power_granularity() noexcept { return 1000u; }

namespace {
bool rtc_wait(uint32_t mask, uint32_t want, uint32_t limit) noexcept {
    while ((MCFRAME_RTC_ICSR & mask) != want) {
        if (--limit == 0u) return false;
    }
    return true;
}
uint32_t ceil_seconds(uint32_t ms) noexcept {
    uint32_t s = ms / 1000u;
    if ((ms % 1000u) != 0u || s == 0u) ++s;
    return s;
}

template <typename Reg>
bool wait_value(Reg& reg, uint32_t mask, uint32_t want, uint32_t limit) noexcept {
    while ((reg & mask) != want) {
        if (--limit == 0u) return false;
    }
    return true;
}

struct ClockState {
    uint32_t cr;
    uint32_t pllcfgr;
    uint32_t cfgr;
    uint32_t acr;
    uint32_t sysclk;
};

ClockState save_clock() noexcept {
    return ClockState{RCC->CR, RCC->PLLCFGR, RCC->CFGR, FLASH->ACR, SystemCoreClock};
}

bool restore_clock(const ClockState& saved) noexcept {
    // STOP оставляет ядро на HSI. Сначала штатно переходим на HSI, затем
    // возвращаем PLL/HSE и только после этого — делители и SW.
    RCC->CR |= RCC_CR_HSION;
    if (!wait_value(RCC->CR, RCC_CR_HSIRDY, RCC_CR_HSIRDY, 1000000u)) return false;
    RCC->CFGR = (RCC->CFGR & ~(RCC_CFGR_SW | RCC_CFGR_SWS)) | RCC_CFGR_SW_HSI;
    if (!wait_value(RCC->CFGR, RCC_CFGR_SWS, RCC_CFGR_SWS_HSI, 1000000u)) return false;

    RCC->CR &= ~RCC_CR_PLLON;
    if (!wait_value(RCC->CR, RCC_CR_PLLRDY, 0u, 1000000u)) return false;
    RCC->PLLCFGR = saved.pllcfgr;

    if ((saved.cr & RCC_CR_HSEON) != 0u) {
        RCC->CR |= RCC_CR_HSEON;
        if (!wait_value(RCC->CR, RCC_CR_HSERDY, RCC_CR_HSERDY, 1000000u)) return false;
    }
    FLASH->ACR = (FLASH->ACR & ~FLASH_ACR_LATENCY) | (saved.acr & FLASH_ACR_LATENCY);

    if ((saved.cr & RCC_CR_PLLON) != 0u) {
        RCC->CR |= RCC_CR_PLLON;
        if (!wait_value(RCC->CR, RCC_CR_PLLRDY, RCC_CR_PLLRDY, 1000000u)) return false;
    }

    RCC->CFGR = (RCC->CFGR & ~(RCC_CFGR_SW | RCC_CFGR_SWS)) |
                (saved.cfgr & ~(RCC_CFGR_SW | RCC_CFGR_SWS));
    RCC->CFGR = (RCC->CFGR & ~(RCC_CFGR_SW | RCC_CFGR_SWS)) |
                (saved.cfgr & RCC_CFGR_SW);
    if (!wait_value(RCC->CFGR, RCC_CFGR_SWS, saved.cfgr & RCC_CFGR_SWS, 1000000u)) {
        return false;
    }
    SystemCoreClock = saved.sysclk;
    return true;
}
}

uint32_t power_deep_sleep(uint32_t max_ms) noexcept {
    if (max_ms == 0u) return 0u;
    const Status rst = stm32f4g4::rtc::backend().init();
    if (rst == Status::HardwareError) return 0u;

    uint32_t secs = ceil_seconds(max_ms);
    if (secs > 0xFFFFu) secs = 0xFFFFu;

    MCFRAME_RCC_APB1ENR |= (1u << 28) | RCC_APB1ENR_RTCAPBEN;
    MCFRAME_PWR_CR1 |= PWR_CR_DBP;

    // RTC wakeup timer: WUTE=0 -> WUTWF -> WUTR -> WUTE/WUTIE.
    RTC->WPR = 0xCAu; RTC->WPR = 0x53u;
    RTC->CR &= ~RTC_CR_WUTE;
    if (!rtc_wait(RTC_ICSR_WUTWF, RTC_ICSR_WUTWF, 100000u)) { RTC->WPR = 0xFFu; return 0u; }
    RTC->CR = (RTC->CR & ~RTC_CR_WUCKSEL) | RTC_CR_WUCKSEL_CK_SPRE;
    MCFRAME_RTC_CLEAR_WUTF();
    RTC->WUTR = secs - 1u;
    // Фаза секундного счётчика нужна, чтобы вернуть фактически проспанное
    // время, а не запрошенное: будильник срабатывает на следующей границе
    // ck_spre, поэтому WUTR=secs-1 даёт от (secs-1) до secs секунд.
    const uint32_t ssr_phase = RTC->SSR & 0xFFFFu;
    RTC->CR |= RTC_CR_WUTE | RTC_CR_WUTIE;
    RTC->WPR = 0xFFu;

    // RTC wakeup приходит на EXTI line 22 (F4) / 20 (G4) по восходящему
    // фронту (RTSR) и должен быть разрешён в NVIC.
    g_rtc_wakeup_irq = false;
    EXTI->PR = (1u << RTC_WAKEUP_EXTI_LINE);
    NVIC->ICPR[0] = (1u << RTC_WKUP_IRQn);
    EXTI->RTSR |= (1u << RTC_WAKEUP_EXTI_LINE);
    EXTI->IMR |= (1u << RTC_WAKEUP_EXTI_LINE);
    NVIC->ISER[0] = (1u << RTC_WKUP_IRQn);

    // STOP сбрасывает PLL/HSE: сохраняем тактирование до остановки ядра.
    const ClockState clock = save_clock();

    // STOP: F4 — LPDS=1, PDDS=0; G4 — LPMS=STOP1; SLEEPDEEP=1.
#if defined(MCFRAME_SOC_STM32G4)
    PWR->CR1 = (PWR->CR1 & ~PWR_CR1_LPMS) | PWR_CR1_LPMS_STOP1;
#else
    PWR->CR = (PWR->CR | PWR_CR_LPDS) & ~PWR_CR_PDDS;
#endif
    SCB->SCR |= SCB_SCR_SLEEPDEEP_Msk;
    __DSB();
    __WFI();
    SCB->SCR &= ~SCB_SCR_SLEEPDEEP_Msk;
    const bool rtc_wakeup = g_rtc_wakeup_irq || (MCFRAME_RTC_WUTF != 0u);

    // После STOP ядро снова на HSI: восстановить PLL/часы.
    if (!restore_clock(clock)) SystemCoreClock = 16000000u;

    EXTI->IMR &= ~(1u << RTC_WAKEUP_EXTI_LINE);
    EXTI->RTSR &= ~(1u << RTC_WAKEUP_EXTI_LINE);
    EXTI->PR = (1u << RTC_WAKEUP_EXTI_LINE);
    NVIC->ICER[0] = (1u << RTC_WKUP_IRQn);
    NVIC->ICPR[0] = (1u << RTC_WKUP_IRQn);
    RTC->WPR = 0xCAu; RTC->WPR = 0x53u;
    RTC->CR &= ~(RTC_CR_WUTE | RTC_CR_WUTIE);
    MCFRAME_RTC_CLEAR_WUTF();
    RTC->WPR = 0xFFu;
    if (!rtc_wakeup) return 0u;
    // Будильник отсчитывает (WUTR+1) периодов ck_spre; первый тик придёт
    // через ((SSR+1)/(PREDIV_S+1)) секунды. Это и есть фактическое время.
    const uint32_t prediv_s = RTC->PRER & 0x7FFFu;
    uint32_t ssr = ssr_phase;
    if (ssr > prediv_s) ssr = prediv_s;
    const uint32_t ticks = prediv_s + 1u;
    const uint32_t frac_ms = static_cast<uint32_t>(
        (static_cast<uint64_t>(ssr + 1u) * 1000u + ticks / 2u) / ticks);
    return (secs - 1u) * 1000u + frac_ms;
}
PowerOps kPowerOps{&power_caps, &power_sysclk, &power_profile,
                         &power_horizon, &power_granularity, &power_deep_sleep};

// ── IWDG F4/G4 ───────────────────────────────────────────────────────────────
constexpr uint32_t kIwdgLsiHz = 32000u;
// IWDG_PR = 0..6 => делители 4, 8, 16, 32, 64, 128, 256.
constexpr uint32_t kIwdgPrescalerCount = 7u;
constexpr uint32_t kIwdgReloadMax      = 4096u;   // RLR 12 бит, считает RLR+1

struct IwdgChoice {
    uint32_t pr         = 0u;
    uint32_t rlr        = 0u;
    uint32_t timeout_ms = 0u;
};

// Подобрать ближайший таймаут не меньше requested_ms. Малый предделитель
// даёт лучшее разрешение, поэтому берём первый, в который влезает RLR.
bool choose_iwdg(uint32_t requested_ms, IwdgChoice& out) noexcept {
    if (requested_ms == 0u) return false;
    for (uint32_t pr = 0u; pr < kIwdgPrescalerCount; ++pr) {
        const uint64_t div = 4ull << pr;
        const uint64_t num = static_cast<uint64_t>(requested_ms) * kIwdgLsiHz;
        const uint64_t den = 1000ull * div;
        // Считаем с запасом вверх: сработать раньше срока нельзя.
        const uint64_t ticks = (num + den - 1ull) / den;
        if (ticks == 0ull || ticks > kIwdgReloadMax) continue;
        out.pr         = pr;
        out.rlr        = static_cast<uint32_t>(ticks) - 1u;
        out.timeout_ms = static_cast<uint32_t>((ticks * div * 1000ull) / kIwdgLsiHz);
        return true;
    }
    return false;
}

uint32_t wd_caps() noexcept {
    return static_cast<uint32_t>(WatchdogCaps::Hardware) |
           static_cast<uint32_t>(WatchdogCaps::ResetCause) |
           static_cast<uint32_t>(WatchdogCaps::BackupNote);
}
uint32_t wd_closest(uint32_t requested_ms) noexcept {
    IwdgChoice choice{};
    return choose_iwdg(requested_ms, choice) ? choice.timeout_ms : 0u;
}
bool wd_start(uint32_t timeout_ms) noexcept {
    IwdgChoice choice{};
    if (!choose_iwdg(timeout_ms, choice)) return false;
    IWDG->KR = 0x5555u;
    // PVU/RVU: запись PR/RLR применяется не мгновенно.
    for (uint32_t g = 100000u; (IWDG->SR & 1u) != 0u && g != 0u; --g) { }
    IWDG->PR = choice.pr;
    for (uint32_t g = 100000u; (IWDG->SR & 2u) != 0u && g != 0u; --g) { }
    IWDG->RLR = choice.rlr;
    for (uint32_t g = 100000u; (IWDG->SR & 2u) != 0u && g != 0u; --g) { }
    IWDG->KR = 0xAAAAu;
    IWDG->KR = 0xCCCCu;
    return true;
}
void wd_kick() noexcept { IWDG->KR = 0xAAAAu; }
bool wd_stop() noexcept { return false; }
bool wd_note_write(uint32_t index, uint16_t value) noexcept {
    if (index >= 20u) return false;
    MCFRAME_RCC_APB1ENR |= (1u << 28) | RCC_APB1ENR_RTCAPBEN;
    MCFRAME_PWR_CR1 |= PWR_CR_DBP;
    MCFRAME_RTC_BKP(index) = value;
    return true;
}
uint16_t wd_note_read(uint32_t index) noexcept {
    if (index >= 20u) return 0u;
    MCFRAME_RCC_APB1ENR |= (1u << 28) | RCC_APB1ENR_RTCAPBEN;
    MCFRAME_PWR_CR1 |= PWR_CR_DBP;
    return static_cast<uint16_t>(MCFRAME_RTC_BKP(index) & 0xFFFFu);
}
uint32_t wd_reset_cause() noexcept {
    const uint32_t csr = MCFRAME_RCC_CSR;
    // RMVF очищает все флаги причины сброса.
    MCFRAME_RCC_CSR |= RCC_CSR_RMVF;
    uint32_t out = static_cast<uint32_t>(ResetCause::Unknown);
    if ((csr & RCC_CSR_IWDGRSTF) != 0u) out |= static_cast<uint32_t>(ResetCause::IndependentWatchdog);
    if ((csr & RCC_CSR_SFTRSTF) != 0u) out |= static_cast<uint32_t>(ResetCause::Software);
    if ((csr & RCC_CSR_PORRSTF) != 0u) out |= static_cast<uint32_t>(ResetCause::PowerOn);
    if ((csr & RCC_CSR_PINRSTF) != 0u) out |= static_cast<uint32_t>(ResetCause::Pin);
    if ((csr & RCC_CSR_LPWRRSTF) != 0u) out |= static_cast<uint32_t>(ResetCause::LowPower);
    return out;
}
WatchdogOps kWatchdogOps{&wd_caps, &wd_closest, &wd_start, &wd_kick,
                               &wd_stop, &wd_note_write, &wd_note_read,
                               &wd_reset_cause};


} // namespace embed::platform

extern "C" void RTC_WKUP_IRQHandler(void) {
    MCFRAME_RTC_CLEAR_WUTF();
    EXTI->PR = (1u << RTC_WAKEUP_EXTI_LINE);
    g_rtc_wakeup_irq = true;
}
