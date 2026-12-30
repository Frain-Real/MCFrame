// tests/host/stm32m4_regs_fake.hpp
// ---------------------------------------------------------------------------
// Модель регистров F4/G4 для host-тестов power_m4.cpp и rtc_m4.cpp.
// Заменяет stm32m4_min.h целиком (подключается через MCFRAME_STM32M4_REGS_FAKE):
// ожидание флагов в драйверах должно видеть их изменение, поэтому обычные
// uint32_t-поля здесь не годятся — нужны read/write-хуки.
// ---------------------------------------------------------------------------
#pragma once

#include <cstdint>

// --- Константы (зеркало stm32m4_min.h) --------------------------------------
constexpr uint32_t SCB_SCR_SLEEPDEEP_Msk = 1u << 2;

constexpr uint32_t RTC_CR_WUCKSEL          = 7u;
constexpr uint32_t RTC_CR_WUCKSEL_CK_SPRE  = 4u;
constexpr uint32_t RTC_CR_WUTE             = 1u << 10;
constexpr uint32_t RTC_CR_WUTIE            = 1u << 14;
constexpr uint32_t RTC_ISR_WUTF            = 1u << 10;
constexpr uint32_t RTC_ISR_INIT            = 1u << 7;
constexpr uint32_t RTC_ISR_INITF           = 1u << 6;
constexpr uint32_t RTC_ISR_RSF             = 1u << 5;
constexpr uint32_t RTC_ISR_WUTWF           = 1u << 2;
constexpr uint32_t RTC_WKUP_IRQn           = 3u;
constexpr uint32_t RTC_WAKEUP_EXTI_LINE    = 22u;

constexpr uint32_t RCC_CR_HSION   = 1u << 0;
constexpr uint32_t RCC_CR_HSIRDY  = 1u << 1;
constexpr uint32_t RCC_CR_HSEON   = 1u << 16;
constexpr uint32_t RCC_CR_HSERDY  = 1u << 17;
constexpr uint32_t RCC_CR_PLLON   = 1u << 24;
constexpr uint32_t RCC_CR_PLLRDY  = 1u << 25;
constexpr uint32_t RCC_CFGR_SW    = 3u << 0;
constexpr uint32_t RCC_CFGR_SWS   = 3u << 2;
constexpr uint32_t RCC_CFGR_SW_HSI  = 0u;
constexpr uint32_t RCC_CFGR_SW_HSE  = 1u;
constexpr uint32_t RCC_CFGR_SW_PLL  = 2u;
constexpr uint32_t RCC_CFGR_SWS_HSI = 0u;
constexpr uint32_t RCC_CFGR_SWS_HSE = 4u;
constexpr uint32_t RCC_CFGR_SWS_PLL = 8u;
constexpr uint32_t RCC_CFGR_HPRE  = 0xFu << 4;
constexpr uint32_t RCC_CFGR_PPRE1 = 0x7u << 10;
constexpr uint32_t RCC_CFGR_PPRE2 = 0x7u << 13;
constexpr uint32_t RCC_BDCR_LSEON  = 1u << 0;
constexpr uint32_t RCC_BDCR_LSERDY = 1u << 1;
constexpr uint32_t RCC_BDCR_RTCSEL = 3u << 8;
constexpr uint32_t RCC_BDCR_RTCEN  = 1u << 15;
constexpr uint32_t RCC_CSR_LSION   = 1u << 0;
constexpr uint32_t RCC_CSR_LSIRDY  = 1u << 1;
constexpr uint32_t RCC_CSR_IWDGRSTF = 1u << 29;
constexpr uint32_t RCC_CSR_SFTRSTF  = 1u << 28;
constexpr uint32_t RCC_CSR_PORRSTF  = 1u << 27;
constexpr uint32_t RCC_CSR_PINRSTF  = 1u << 26;
constexpr uint32_t RCC_CSR_LPWRRSTF = 1u << 30;
constexpr uint32_t FLASH_ACR_LATENCY = 0xFu;

constexpr uint32_t PWR_CR_LPDS = 1u << 0;
constexpr uint32_t PWR_CR_PDDS = 1u << 1;
constexpr uint32_t PWR_CR_DBP  = 1u << 8;


namespace embed::test {

template <typename Owner>
class Reg {
public:
    Reg() noexcept = default;

    void bind(Owner* owner, uint8_t index) noexcept {
        owner_ = owner;
        index_ = index;
    }

    Reg& operator=(uint32_t v) noexcept {
        if (owner_ != nullptr) owner_->onRegWrite(index_, v);
        return *this;
    }
    Reg& operator|=(uint32_t v) noexcept { return *this = (read() | v); }
    Reg& operator&=(uint32_t v) noexcept { return *this = (read() & v); }
    operator uint32_t() const noexcept { return read(); }

private:
    uint32_t read() const noexcept {
        return owner_ != nullptr ? owner_->onRegRead(index_) : 0u;
    }

    Owner* owner_ = nullptr;
    uint8_t index_ = 0;
};

// --- RTC --------------------------------------------------------------------
// Регистры CR/ISR/PRER/WUTR защищены WPR (0xCA, 0x53). WUTWF/INITF/RSF
// вычисляются, как в железе, чтобы ожидание в драйвере реально завершалось.
class RtcModel {
public:
    enum : uint8_t {
        kTr = 0, kDr, kCr, kIsr, kPrer, kWutr, kWpr,
        kBkpFirst, kRegCount = kBkpFirst + 20
    };
    struct Regs {
        Reg<RtcModel> TR, DR, CR, ISR, PRER, WUTR, WPR;
        Reg<RtcModel> BKP[20];
    };

    RtcModel() noexcept { bind(); }

    void bind() noexcept {
        regs.TR.bind(this, kTr);
        regs.DR.bind(this, kDr);
        regs.CR.bind(this, kCr);
        regs.ISR.bind(this, kIsr);
        regs.PRER.bind(this, kPrer);
        regs.WUTR.bind(this, kWutr);
        regs.WPR.bind(this, kWpr);
        for (uint8_t i = 0; i < 20; ++i) regs.BKP[i].bind(this, kBkpFirst + i);
    }

    void reset() noexcept {
        for (uint32_t i = 0; i < kRegCount; ++i) val_[i] = 0u;
        unlocked_ = false;
        wpr_state_ = 0;
    }

    uint32_t onRegRead(uint8_t index) noexcept {
        switch (index) {
            case kIsr: {
                uint32_t v = val_[kIsr];
                if ((val_[kCr] & RTC_CR_WUTE) != 0u) v &= ~RTC_ISR_WUTWF;
                else v |= RTC_ISR_WUTWF;
                if ((v & RTC_ISR_INIT) != 0u) v |= RTC_ISR_INITF;
                else v &= ~RTC_ISR_INITF;
                v |= RTC_ISR_RSF;
                return v;
            }
            default:
                return val_[index];
        }
    }
    void onRegWrite(uint8_t index, uint32_t value) noexcept {
        if (index == kWpr) {
            if (value == 0xCAu) {
                wpr_state_ = 1;
            } else if (value == 0x53u && wpr_state_ == 1) {
                unlocked_ = true;
                wpr_state_ = 0;
            } else {
                unlocked_ = false;
                wpr_state_ = 0;
            }
            val_[kWpr] = value;
            return;
        }
        if (index >= kBkpFirst) {
            val_[index] = value;
            return;
        }
        if (!unlocked_) return;
        val_[index] = value;
    }

    void fire_wakeup() noexcept { val_[kIsr] |= RTC_ISR_WUTF; }

    bool unlocked() const noexcept { return unlocked_; }
    uint32_t cr() const noexcept { return val_[kCr]; }
    uint32_t isr() const noexcept {
        RtcModel* self = const_cast<RtcModel*>(this);
        return self->onRegRead(kIsr);
    }
    uint32_t prer() const noexcept { return val_[kPrer]; }
    uint32_t wutr() const noexcept { return val_[kWutr]; }
    uint32_t wucksel() const noexcept { return val_[kCr] & RTC_CR_WUCKSEL; }
    bool wake_enabled() const noexcept { return (val_[kCr] & RTC_CR_WUTE) != 0u; }

    Regs regs;

private:
    uint32_t val_[kRegCount]{};
    bool unlocked_ = false;
    uint8_t wpr_state_ = 0;
};

// --- RCC --------------------------------------------------------------------
class RccModel {
public:
    enum : uint8_t { kCr = 0, kPllcfgr, kCfgr, kApb1enr, kBdcr, kCsr, kRegCount };
    struct Regs { Reg<RccModel> CR, PLLCFGR, CFGR, APB1ENR, BDCR, CSR; };

    RccModel() noexcept { bind(); }

    void bind() noexcept {
        regs.CR.bind(this, kCr);
        regs.PLLCFGR.bind(this, kPllcfgr);
        regs.CFGR.bind(this, kCfgr);
        regs.APB1ENR.bind(this, kApb1enr);
        regs.BDCR.bind(this, kBdcr);
        regs.CSR.bind(this, kCsr);
    }

    void reset() noexcept {
        for (uint32_t i = 0; i < kRegCount; ++i) val_[i] = 0u;
        lse_present = true;
        lsi_present = true;
        hse_present = true;
    }

    uint32_t onRegRead(uint8_t index) noexcept {
        switch (index) {
            case kCr: {
                uint32_t v = val_[kCr];
                v &= ~(RCC_CR_HSIRDY | RCC_CR_HSERDY | RCC_CR_PLLRDY);
                if ((v & RCC_CR_HSION) != 0u) v |= RCC_CR_HSIRDY;
                if ((v & RCC_CR_HSEON) != 0u && hse_present) v |= RCC_CR_HSERDY;
                if ((v & RCC_CR_PLLON) != 0u) v |= RCC_CR_PLLRDY;
                return v;
            }
            case kCfgr: {
                uint32_t v = val_[kCfgr];
                return (v & ~RCC_CFGR_SWS) | ((v & RCC_CFGR_SW) << 2);
            }
            case kBdcr: {
                uint32_t v = val_[kBdcr] & ~RCC_BDCR_LSERDY;
                if ((v & RCC_BDCR_LSEON) != 0u && lse_present) v |= RCC_BDCR_LSERDY;
                return v;
            }
            case kCsr: {
                uint32_t v = val_[kCsr] & ~RCC_CSR_LSIRDY;
                if ((v & RCC_CSR_LSION) != 0u && lsi_present) v |= RCC_CSR_LSIRDY;
                return v;
            }
            default:
                return val_[index];
        }
    }
    void onRegWrite(uint8_t index, uint32_t value) noexcept {
        switch (index) {
            case kCr:
                val_[kCr] = value & ~(RCC_CR_HSIRDY | RCC_CR_HSERDY | RCC_CR_PLLRDY);
                break;
            case kCfgr:
                val_[kCfgr] = value & ~RCC_CFGR_SWS;
                break;
            case kBdcr: {
                const uint32_t old = val_[kBdcr];
                if ((old & RCC_BDCR_RTCSEL) != 0u) {
                    value = (value & ~RCC_BDCR_RTCSEL) | (old & RCC_BDCR_RTCSEL);
                }
                val_[kBdcr] = value & ~RCC_BDCR_LSERDY;
                break;
            }
            case kCsr:
                val_[kCsr] = value & ~RCC_CSR_LSIRDY;
                break;
            default:
                val_[index] = value;
                break;
        }
    }

    uint32_t sws() const noexcept {
        RccModel* self = const_cast<RccModel*>(this);
        return self->onRegRead(kCfgr) & RCC_CFGR_SWS;
    }
    uint32_t cfgr() const noexcept {
        RccModel* self = const_cast<RccModel*>(this);
        return self->onRegRead(kCfgr);
    }
    uint32_t cr() const noexcept {
        RccModel* self = const_cast<RccModel*>(this);
        return self->onRegRead(kCr);
    }
    uint32_t bdcr() const noexcept {
        RccModel* self = const_cast<RccModel*>(this);
        return self->onRegRead(kBdcr);
    }
    uint32_t csr() const noexcept {
        RccModel* self = const_cast<RccModel*>(this);
        return self->onRegRead(kCsr);
    }

    bool lse_present = true;
    bool lsi_present = true;
    bool hse_present = true;

    Regs regs;

private:
    uint32_t val_[kRegCount]{};
};

// --- PWR / EXTI / NVIC / SCB / FLASH / IWDG ---------------------------------
class PwrModel {
public:
    struct Regs { Reg<PwrModel> CR, CSR; };
    PwrModel() noexcept { regs.CR.bind(this, 0); regs.CSR.bind(this, 1); }
    void reset() noexcept { cr = 0u; csr = 0u; }
    uint32_t onRegRead(uint8_t index) noexcept { return index == 0u ? cr : csr; }
    void onRegWrite(uint8_t index, uint32_t value) noexcept {
        if (index == 0u) cr = value;
        else csr = value;
    }
    uint32_t cr = 0u;
    uint32_t csr = 0u;
    Regs regs;
};

class ExtiModel {
public:
    enum : uint8_t { kImr = 0, kEmr, kRtsr, kFtsr, kSwier, kPr, kRegCount };
    struct Regs { Reg<ExtiModel> IMR, EMR, RTSR, FTSR, SWIER, PR; };
    ExtiModel() noexcept { bind(); }
    void bind() noexcept {
        regs.IMR.bind(this, kImr);
        regs.EMR.bind(this, kEmr);
        regs.RTSR.bind(this, kRtsr);
        regs.FTSR.bind(this, kFtsr);
        regs.SWIER.bind(this, kSwier);
        regs.PR.bind(this, kPr);
    }
    void reset() noexcept {
        for (uint32_t i = 0; i < kRegCount; ++i) val_[i] = 0u;
    }
    uint32_t onRegRead(uint8_t index) noexcept { return val_[index]; }
    void onRegWrite(uint8_t index, uint32_t value) noexcept {
        if (index == kPr) val_[kPr] &= ~value;   // запись 1 очищает
        else val_[index] = value;
    }
    bool enabled(uint32_t line) const noexcept { return (val_[kImr] & (1u << line)) != 0u; }
    bool pending(uint32_t line) const noexcept { return (val_[kPr] & (1u << line)) != 0u; }
    void raise(uint32_t line) noexcept { val_[kPr] |= (1u << line); }
    Regs regs;
private:
    uint32_t val_[kRegCount]{};
};

class NvicModel {
public:
    struct Regs {
        Reg<NvicModel> ISER[8];
        Reg<NvicModel> ICER[8];
    };
    NvicModel() noexcept {
        for (uint8_t i = 0; i < 8; ++i) {
            regs.ISER[i].bind(this, i);
            regs.ICER[i].bind(this, static_cast<uint8_t>(8u + i));
        }
    }
    void reset() noexcept { enabled_ = 0u; }
    uint32_t onRegRead(uint8_t index) noexcept {
        return (index == 0u) ? enabled_ : 0u;
    }
    void onRegWrite(uint8_t index, uint32_t value) noexcept {
        if (index == 0u) enabled_ |= value;
        else if (index == 8u) enabled_ &= ~value;
    }
    bool enabled(uint32_t irq) const noexcept { return (enabled_ & (1u << irq)) != 0u; }
    Regs regs;
private:
    uint32_t enabled_ = 0u;
};

class ScbModel {
public:
    struct Regs { Reg<ScbModel> SCR; };
    ScbModel() noexcept { regs.SCR.bind(this, 0); }
    void reset() noexcept { scr_ = 0u; }
    uint32_t onRegRead(uint8_t) noexcept { return scr_; }
    void onRegWrite(uint8_t, uint32_t value) noexcept { scr_ = value; }
    bool sleepdeep() const noexcept { return (scr_ & SCB_SCR_SLEEPDEEP_Msk) != 0u; }
    Regs regs;
private:
    uint32_t scr_ = 0u;
};

class FlashModel {
public:
    struct Regs { Reg<FlashModel> ACR; };
    FlashModel() noexcept { regs.ACR.bind(this, 0); }
    void reset() noexcept { acr_ = 0u; }
    uint32_t onRegRead(uint8_t) noexcept { return acr_; }
    void onRegWrite(uint8_t, uint32_t value) noexcept { acr_ = value; }
    Regs regs;
private:
    uint32_t acr_ = 0u;
};

class IwdgModel {
public:
    enum : uint8_t { kKr = 0, kPr, kRlr, kSr };
    struct Regs { Reg<IwdgModel> KR, PR, RLR, SR; };
    IwdgModel() noexcept {
        regs.KR.bind(this, kKr);
        regs.PR.bind(this, kPr);
        regs.RLR.bind(this, kRlr);
        regs.SR.bind(this, kSr);
    }
    void reset() noexcept { kr = pr = rlr = 0u; }
    uint32_t onRegRead(uint8_t index) noexcept { return index == kSr ? 0u : (index == kKr ? kr : index == kPr ? pr : rlr); }
    void onRegWrite(uint8_t index, uint32_t value) noexcept {
        if (index == kKr) kr = value;
        else if (index == kPr) pr = value;
        else if (index == kRlr) rlr = value;
    }
    uint32_t kr = 0u, pr = 0u, rlr = 0u;
    Regs regs;
};

struct CoreModel {
    uint32_t wfi_calls = 0u;
    uint32_t deep_wfi_calls = 0u;
    uint32_t dsb_calls = 0u;
    bool stuck_in_stop = false;
    bool wake_timer_configured_at_wfi = false;
    bool wake_irq_enabled_at_wfi = false;
    bool wake_exti_enabled_at_wfi = false;
    uint32_t wucksel_at_wfi = 0u;
    uint32_t wutr_at_wfi = 0u;

    void reset() noexcept {
        wfi_calls = deep_wfi_calls = dsb_calls = 0u;
        stuck_in_stop = false;
        wake_timer_configured_at_wfi = false;
        wake_irq_enabled_at_wfi = false;
        wake_exti_enabled_at_wfi = false;
        wucksel_at_wfi = wutr_at_wfi = 0u;
    }
};

extern RtcModel g_rtc;
extern RccModel g_rcc;
extern PwrModel g_pwr;
extern ExtiModel g_exti;
extern NvicModel g_nvic;
extern ScbModel g_scb;
extern FlashModel g_flash;
extern IwdgModel g_iwdg;
extern CoreModel g_core;

void fakeDsb() noexcept;
void fakeWfi() noexcept;

} // namespace embed::test

#define RTC   (&::embed::test::g_rtc.regs)
#define RCC   (&::embed::test::g_rcc.regs)
#define PWR   (&::embed::test::g_pwr.regs)
#define EXTI  (&::embed::test::g_exti.regs)
#define NVIC  (&::embed::test::g_nvic.regs)
#define SCB   (&::embed::test::g_scb.regs)
#define FLASH (&::embed::test::g_flash.regs)
#define IWDG  (&::embed::test::g_iwdg.regs)

#define MCFRAME_RCC_BDCR    (::embed::test::g_rcc.regs.BDCR)
#define MCFRAME_RCC_CSR     (::embed::test::g_rcc.regs.CSR)
#define MCFRAME_RCC_APB1ENR (::embed::test::g_rcc.regs.APB1ENR)

#define __DSB() do { ::embed::test::fakeDsb(); } while (0)
#define __WFI() do { ::embed::test::fakeWfi(); } while (0)
#define __ISB() do { } while (0)

extern "C" uint32_t SystemCoreClock;
extern "C" void SystemInit(void);
