// Модель регистров F4/G4 для host-тестов power_m4.cpp и rtc_m4.cpp.
#pragma once

#include <cstdint>

constexpr uint32_t SCB_SCR_SLEEPDEEP_Msk = 1u << 2;

constexpr uint32_t RTC_CR_WUCKSEL          = 7u;
constexpr uint32_t RTC_CR_WUCKSEL_CK_SPRE  = 4u;
constexpr uint32_t RTC_CR_WUTE             = 1u << 10;
constexpr uint32_t RTC_CR_WUTIE            = 1u << 14;
constexpr uint32_t RTC_ICSR_INIT           = 1u << 7;
constexpr uint32_t RTC_ICSR_INITF          = 1u << 6;
constexpr uint32_t RTC_ICSR_RSF            = 1u << 5;
constexpr uint32_t RTC_ICSR_WUTWF          = 1u << 2;
#if defined(MCFRAME_SOC_STM32G4)
constexpr uint32_t RTC_WUTF                = 1u << 2;
constexpr uint32_t RTC_SCR_CWUTF           = 1u << 2;
#else
constexpr uint32_t RTC_WUTF                = 1u << 10;
constexpr uint32_t RTC_ISR_WUTF            = RTC_WUTF;
constexpr uint32_t RTC_ISR_INIT            = RTC_ICSR_INIT;
constexpr uint32_t RTC_ISR_INITF           = RTC_ICSR_INITF;
constexpr uint32_t RTC_ISR_RSF             = RTC_ICSR_RSF;
constexpr uint32_t RTC_ISR_WUTWF           = RTC_ICSR_WUTWF;
#endif
constexpr uint32_t RTC_WKUP_IRQn           = 3u;
#if defined(MCFRAME_SOC_STM32G4)
constexpr uint32_t RTC_WAKEUP_EXTI_LINE    = 20u;
#else
constexpr uint32_t RTC_WAKEUP_EXTI_LINE    = 22u;
#endif

#if defined(MCFRAME_SOC_STM32G4)
constexpr uint32_t RCC_CR_HSION   = 1u << 8;
constexpr uint32_t RCC_CR_HSIRDY  = 1u << 10;
#else
constexpr uint32_t RCC_CR_HSION   = 1u << 0;
constexpr uint32_t RCC_CR_HSIRDY  = 1u << 1;
#endif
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
#if defined(MCFRAME_SOC_STM32G4)
constexpr uint32_t RCC_CFGR_PPRE1 = 0x7u << 8;
constexpr uint32_t RCC_CFGR_PPRE2 = 0x7u << 11;
#else
constexpr uint32_t RCC_CFGR_PPRE1 = 0x7u << 10;
constexpr uint32_t RCC_CFGR_PPRE2 = 0x7u << 13;
#endif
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
constexpr uint32_t RCC_CSR_LPWRRSTF = 1u << 31;
#if defined(MCFRAME_SOC_STM32G4)
constexpr uint32_t RCC_CSR_RMVF     = 1u << 23;
#else
constexpr uint32_t RCC_CSR_RMVF     = 1u << 24;
#endif
constexpr uint32_t FLASH_ACR_LATENCY = 0xFu;

constexpr uint32_t PWR_CR_DBP  = 1u << 8;
#if defined(MCFRAME_SOC_STM32G4)
constexpr uint32_t PWR_CR1_LPMS        = 7u;
constexpr uint32_t PWR_CR1_LPMS_STOP0  = 0u;
constexpr uint32_t PWR_CR1_LPMS_STOP1  = 1u;
constexpr uint32_t PWR_CR2_PVDE        = 1u << 0;
constexpr uint32_t PWR_CR2_PLS         = 7u << 1;
constexpr uint32_t PWR_SR2_PVDO        = 1u << 11;
#else
constexpr uint32_t PWR_CR_LPDS = 1u << 0;
constexpr uint32_t PWR_CR_PDDS = 1u << 1;
#endif
constexpr uint32_t RCC_APB1ENR_RTCAPBEN =
#if defined(MCFRAME_SOC_STM32G4)
    1u << 10;
#else
    0u;
#endif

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

// RTC: CR/ISR/PRER/WUTR защищены WPR (0xCA, 0x53); WUTWF/INITF/RSF вычисляются.
class RtcModel {
public:
#if defined(MCFRAME_SOC_STM32G4)
    enum : uint8_t {
        kTr = 0, kDr, kSsr, kIcsr, kPrer, kWutr, kCr, kWpr, kSr, kMisr, kScr, kRegCount
    };
    struct Regs {
        Reg<RtcModel> TR, DR, SSR, ICSR, PRER, WUTR, CR, WPR, SR, MISR, SCR;
    };
#else
    enum : uint8_t {
        kTr = 0, kDr, kCr, kIsr, kPrer, kWutr, kWpr, kSsr,
        kBkpFirst, kRegCount = kBkpFirst + 20
    };
    struct Regs {
        Reg<RtcModel> TR, DR, CR, ISR, PRER, WUTR, WPR, SSR;
        Reg<RtcModel> BKP[20];
    };
#endif

    RtcModel() noexcept { bind(); }

    void bind() noexcept {
        regs.TR.bind(this, kTr);
        regs.DR.bind(this, kDr);
#if defined(MCFRAME_SOC_STM32G4)
        regs.SSR.bind(this, kSsr);
        regs.ICSR.bind(this, kIcsr);
        regs.PRER.bind(this, kPrer);
        regs.WUTR.bind(this, kWutr);
        regs.CR.bind(this, kCr);
        regs.WPR.bind(this, kWpr);
        regs.SR.bind(this, kSr);
        regs.MISR.bind(this, kMisr);
        regs.SCR.bind(this, kScr);
#else
        regs.CR.bind(this, kCr);
        regs.ISR.bind(this, kIsr);
        regs.PRER.bind(this, kPrer);
        regs.WUTR.bind(this, kWutr);
        regs.WPR.bind(this, kWpr);
        regs.SSR.bind(this, kSsr);
        for (uint8_t i = 0; i < 20; ++i) regs.BKP[i].bind(this, kBkpFirst + i);
#endif
    }

    void reset() noexcept {
        for (uint32_t i = 0; i < kRegCount; ++i) val_[i] = 0u;
        unlocked_ = false;
        wpr_state_ = 0;
        rollover_on_dr_read_ = false;
        rollover_dr_ = 0;
    }

    uint32_t onRegRead(uint8_t index) noexcept {
        if (index == kDr && rollover_on_dr_read_) {
            // Переход через полночь между чтением TR и DR.
            val_[kTr] = 0u;
            val_[kDr] = rollover_dr_;
            rollover_on_dr_read_ = false;
        }
        switch (index) {
#if defined(MCFRAME_SOC_STM32G4)
            case kIcsr: {
                uint32_t v = val_[kIcsr];
                if ((val_[kCr] & RTC_CR_WUTE) != 0u) v &= ~RTC_ICSR_WUTWF;
                else v |= RTC_ICSR_WUTWF;
                if ((v & RTC_ICSR_INIT) != 0u) v |= RTC_ICSR_INITF;
                else v &= ~RTC_ICSR_INITF;
                v |= RTC_ICSR_RSF;
                return v;
            }
#else
            case kIsr: {
                uint32_t v = val_[kIsr];
                if ((val_[kCr] & RTC_CR_WUTE) != 0u) v &= ~RTC_ISR_WUTWF;
                else v |= RTC_ISR_WUTWF;
                if ((v & RTC_ISR_INIT) != 0u) v |= RTC_ISR_INITF;
                else v &= ~RTC_ISR_INITF;
                v |= RTC_ISR_RSF;
                return v;
            }
#endif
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
#if defined(MCFRAME_SOC_STM32G4)
        if (index == kScr) {
            if ((value & RTC_SCR_CWUTF) != 0u) val_[kSr] &= ~RTC_WUTF;
            return;
        }
#else
        // RM0090: RTC_ISR[13:8] (ALRAF/ALRBF/WUTF/TSF/TSOVF/TAMP1F) доступны
        // для записи без снятия защиты RTC; WUTF нужно снимать в обработчике.
        if (index == kIsr && !unlocked_) {
            val_[kIsr] = (val_[kIsr] & ~0x3F00u) | (value & 0x3F00u);
            return;
        }
        if (index >= kBkpFirst) {
            val_[index] = value;
            return;
        }
#endif
        if (!unlocked_) return;
        val_[index] = value;
    }

    void fire_wakeup() noexcept {
#if defined(MCFRAME_SOC_STM32G4)
        val_[kSr] |= RTC_WUTF;
#else
        val_[kIsr] |= RTC_ISR_WUTF;
#endif
    }

    bool unlocked() const noexcept { return unlocked_; }
    uint32_t cr() const noexcept { return val_[kCr]; }
    uint32_t isr() const noexcept {
#if defined(MCFRAME_SOC_STM32G4)
        RtcModel* self = const_cast<RtcModel*>(this);
        return self->onRegRead(kIcsr);
#else
        RtcModel* self = const_cast<RtcModel*>(this);
        return self->onRegRead(kIsr);
#endif
    }
    uint32_t wutf() const noexcept {
#if defined(MCFRAME_SOC_STM32G4)
        return val_[kSr] & RTC_WUTF;
#else
        RtcModel* self = const_cast<RtcModel*>(this);
        return self->onRegRead(kIsr) & RTC_ISR_WUTF;
#endif
    }
    uint32_t prer() const noexcept { return val_[kPrer]; }
    uint32_t wutr() const noexcept { return val_[kWutr]; }
    uint32_t wucksel() const noexcept { return val_[kCr] & RTC_CR_WUCKSEL; }
    bool wake_enabled() const noexcept { return (val_[kCr] & RTC_CR_WUTE) != 0u; }
    void set_ssr(uint32_t value) noexcept { val_[kSsr] = value; }
    void set_calendar(uint32_t tr, uint32_t dr) noexcept {
        val_[kTr] = tr;
        val_[kDr] = dr;
    }
    /// Следующее чтение DR переведёт календарь на следующие сутки (00:00:00).
    void arm_midnight_rollover(uint32_t next_dr) noexcept {
        rollover_on_dr_read_ = true;
        rollover_dr_ = next_dr;
    }

    Regs regs;

private:
    uint32_t val_[kRegCount]{};
    bool unlocked_ = false;
    uint8_t wpr_state_ = 0;
    bool rollover_on_dr_read_ = false;
    uint32_t rollover_dr_ = 0;
};

#if defined(MCFRAME_SOC_STM32G4)
class TampModel {
public:
    struct Regs { Reg<TampModel> BKP[32]; };
    TampModel() noexcept {
        for (uint8_t i = 0; i < 32; ++i) regs.BKP[i].bind(this, i);
    }
    void reset() noexcept {
        for (uint32_t i = 0; i < 32; ++i) val_[i] = 0u;
    }
    uint32_t onRegRead(uint8_t index) noexcept { return val_[index]; }
    void onRegWrite(uint8_t index, uint32_t value) noexcept { val_[index] = value; }
    Regs regs;
private:
    uint32_t val_[32]{};
};
#endif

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

class PwrModel {
public:
#if defined(MCFRAME_SOC_STM32G4)
    enum : uint8_t { kCr1 = 0, kCr2, kCr3, kCr4, kSr1, kSr2, kScr, kRegCount };
    struct Regs { Reg<PwrModel> CR1, CR2, CR3, CR4, SR1, SR2, SCR; };
    PwrModel() noexcept { bind(); }
    void bind() noexcept {
        regs.CR1.bind(this, kCr1);
        regs.CR2.bind(this, kCr2);
        regs.CR3.bind(this, kCr3);
        regs.CR4.bind(this, kCr4);
        regs.SR1.bind(this, kSr1);
        regs.SR2.bind(this, kSr2);
        regs.SCR.bind(this, kScr);
    }
    void reset() noexcept {
        for (uint32_t i = 0; i < kRegCount; ++i) val_[i] = 0u;
    }
    uint32_t onRegRead(uint8_t index) noexcept { return val_[index]; }
    void onRegWrite(uint8_t index, uint32_t value) noexcept { val_[index] = value; }
    uint32_t cr1() const noexcept { return val_[kCr1]; }
    uint32_t cr2() const noexcept { return val_[kCr2]; }
    uint32_t sr2() const noexcept { return val_[kSr2]; }
    Regs regs;
private:
    uint32_t val_[kRegCount]{};
#else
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
#endif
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
    bool rising(uint32_t line) const noexcept { return (val_[kRtsr] & (1u << line)) != 0u; }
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
        Reg<NvicModel> ISPR[8];
        Reg<NvicModel> ICPR[8];
    };
    NvicModel() noexcept {
        for (uint8_t i = 0; i < 8; ++i) {
            regs.ISER[i].bind(this, i);
            regs.ICER[i].bind(this, static_cast<uint8_t>(8u + i));
            regs.ISPR[i].bind(this, static_cast<uint8_t>(16u + i));
            regs.ICPR[i].bind(this, static_cast<uint8_t>(24u + i));
        }
    }
    void reset() noexcept {
        enabled_ = 0u;
        pending_ = 0u;
    }
    uint32_t onRegRead(uint8_t index) noexcept {
        if (index == 0u) return enabled_;
        if (index == 16u) return pending_;
        return 0u;
    }
    void onRegWrite(uint8_t index, uint32_t value) noexcept {
        if (index == 0u) enabled_ |= value;
        else if (index == 8u) enabled_ &= ~value;
        else if (index == 16u) pending_ |= value;
        else if (index == 24u) pending_ &= ~value;
    }
    bool enabled(uint32_t irq) const noexcept { return (enabled_ & (1u << irq)) != 0u; }
    bool pending(uint32_t irq) const noexcept { return (pending_ & (1u << irq)) != 0u; }
    void raise(uint32_t irq) noexcept { pending_ |= (1u << irq); }
    Regs regs;
private:
    uint32_t enabled_ = 0u;
    uint32_t pending_ = 0u;
};

class ScbModel {
public:
    struct Regs { Reg<ScbModel> SCR; Reg<ScbModel> VTOR; };
    ScbModel() noexcept {
        regs.SCR.bind(this, 0);
        regs.VTOR.bind(this, 1);
    }
    void reset() noexcept {
        scr_ = 0u;
        vtor_ = 0u;
    }
    uint32_t onRegRead(uint8_t index) noexcept { return index == 0u ? scr_ : vtor_; }
    void onRegWrite(uint8_t index, uint32_t value) noexcept {
        if (index == 0u) scr_ = value;
        else vtor_ = value;
    }
    bool sleepdeep() const noexcept { return (scr_ & SCB_SCR_SLEEPDEEP_Msk) != 0u; }
    uint32_t vtor() const noexcept { return vtor_; }
    void set_vtor(uint32_t value) noexcept { vtor_ = value; }
    Regs regs;
private:
    uint32_t scr_ = 0u;
    uint32_t vtor_ = 0u;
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
    bool wake_exti_rising_at_wfi = false;
    bool wake_without_rtc = false;
    uint32_t wucksel_at_wfi = 0u;
    uint32_t wutr_at_wfi = 0u;
    uint32_t pwr_lpms_at_wfi = 0u;
    bool pwr_db_in_stop_at_wfi = false;
    bool rtc_apb_clock_at_wfi = false;

    void reset() noexcept {
        wfi_calls = deep_wfi_calls = dsb_calls = 0u;
        stuck_in_stop = false;
        wake_timer_configured_at_wfi = false;
        wake_irq_enabled_at_wfi = false;
        wake_exti_enabled_at_wfi = false;
        wake_exti_rising_at_wfi = false;
        wake_without_rtc = false;
        wucksel_at_wfi = wutr_at_wfi = 0u;
        pwr_lpms_at_wfi = 0u;
        pwr_db_in_stop_at_wfi = false;
        rtc_apb_clock_at_wfi = false;
    }
};

extern RtcModel g_rtc;
#if defined(MCFRAME_SOC_STM32G4)
extern TampModel g_tamp;
#endif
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

}

#define RTC   (&::embed::test::g_rtc.regs)
#define RCC   (&::embed::test::g_rcc.regs)
#define PWR   (&::embed::test::g_pwr.regs)
#define EXTI  (&::embed::test::g_exti.regs)
#define NVIC  (&::embed::test::g_nvic.regs)
#define SCB   (&::embed::test::g_scb.regs)
#define FLASH (&::embed::test::g_flash.regs)
#define IWDG  (&::embed::test::g_iwdg.regs)
#if defined(MCFRAME_SOC_STM32G4)
#define TAMP  (&::embed::test::g_tamp.regs)
#endif

#define MCFRAME_RCC_BDCR    (::embed::test::g_rcc.regs.BDCR)
#define MCFRAME_RCC_CSR     (::embed::test::g_rcc.regs.CSR)
#define MCFRAME_RCC_APB1ENR (::embed::test::g_rcc.regs.APB1ENR)
#if defined(MCFRAME_SOC_STM32G4)
#define MCFRAME_PWR_CR1     (::embed::test::g_pwr.regs.CR1)
#define MCFRAME_RTC_ICSR    (::embed::test::g_rtc.regs.ICSR)
#define MCFRAME_RTC_WUTF    (::embed::test::g_rtc.wutf() != 0u)
#define MCFRAME_RTC_CLEAR_WUTF() do { ::embed::test::g_rtc.regs.SCR = RTC_SCR_CWUTF; } while (0)
#define MCFRAME_RTC_BKP(i)  (::embed::test::g_tamp.regs.BKP[(i)])
#else
#define MCFRAME_PWR_CR1     (::embed::test::g_pwr.regs.CR)
#define MCFRAME_RTC_ICSR    (::embed::test::g_rtc.regs.ISR)
#define MCFRAME_RTC_WUTF    (::embed::test::g_rtc.wutf() != 0u)
#define MCFRAME_RTC_CLEAR_WUTF() do { ::embed::test::g_rtc.regs.ISR &= ~RTC_ISR_WUTF; } while (0)
#define MCFRAME_RTC_BKP(i)  (::embed::test::g_rtc.regs.BKP[(i)])
#endif

#define __DSB() do { ::embed::test::fakeDsb(); } while (0)
#define __WFI() do { ::embed::test::fakeWfi(); } while (0)
#define __ISB() do { } while (0)

extern "C" uint32_t SystemCoreClock;
extern "C" void SystemInit(void);

// ── Общий тестовый стенд power/rtc ─────────────────────────────────────────
// Подключается только тестовыми .cpp (MCFRAME_M4_POWER_TEST_HARNESS): в
// остальных TU (power_m4.cpp/rtc_m4.cpp) модель остаётся без host-зависимостей.
#if defined(MCFRAME_M4_POWER_TEST_HARNESS)

#include "rtc_m4.hpp"
#include "os/iplatform.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

extern "C" void RTC_WKUP_IRQHandler(void);

#define EXPECT(cond, what) do { \
    if (!(cond)) { std::printf("FAIL: %s\n", what); ++::embed::test::g_failures; } \
} while (0)

namespace embed::platform {
uint32_t power_deep_sleep(uint32_t max_ms) noexcept;
extern WatchdogOps kWatchdogOps;
}

namespace embed::test {

RtcModel g_rtc;
#if defined(MCFRAME_SOC_STM32G4)
TampModel g_tamp;
#endif
RccModel g_rcc;
PwrModel g_pwr;
ExtiModel g_exti;
NvicModel g_nvic;
ScbModel g_scb;
FlashModel g_flash;
IwdgModel g_iwdg;
CoreModel g_core;

int g_failures = 0;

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
#if defined(MCFRAME_SOC_STM32G4)
    g_core.pwr_lpms_at_wfi = g_pwr.cr1() & PWR_CR1_LPMS;
    g_core.pwr_db_in_stop_at_wfi = (g_pwr.cr1() & PWR_CR_DBP) != 0u;
    g_core.rtc_apb_clock_at_wfi =
        (g_rcc.regs.APB1ENR & RCC_APB1ENR_RTCAPBEN) != 0u;
#endif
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

} // namespace embed::test

uint32_t SystemCoreClock = 16000000u;
static uint32_t g_system_init_calls = 0u;
extern "C" void SystemInit(void) {
    ++g_system_init_calls;
    embed::test::g_scb.set_vtor(0x08000000u);   // как system_stm32f4/g4.c
}

namespace embed::test {

inline void reset_all() noexcept {
    g_rtc.reset();
#if defined(MCFRAME_SOC_STM32G4)
    g_tamp.reset();
#endif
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

/// Ночной сон: RTC wakeup 1 Гц (WUCKSEL) -> EXTI line 22 (F4) / 20 (G4) -> NVIC,
/// всё снимается после STOP; RTC/EXTI/NVIC не должны остаться взведёнными.
inline void test_wakeup_source() noexcept {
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
           "RTC wakeup EXTI line unmasked before STOP");
    EXPECT(g_core.wake_exti_rising_at_wfi,
           "RTC wakeup EXTI line rising edge enabled (RTSR) before STOP");
#if defined(MCFRAME_SOC_STM32G4)
    EXPECT(RTC_WAKEUP_EXTI_LINE == 20u, "G4 RTC wakeup uses EXTI line 20");
#else
    EXPECT(RTC_WAKEUP_EXTI_LINE == 22u, "F4 RTC wakeup uses EXTI line 22");
#endif
#if defined(MCFRAME_SOC_STM32G4)
    EXPECT(g_core.pwr_lpms_at_wfi == PWR_CR1_LPMS_STOP1,
           "G4 enters STOP1 in PWR_CR1.LPMS");
    EXPECT(g_core.pwr_db_in_stop_at_wfi, "G4 DBP set in PWR_CR1");
    EXPECT(g_core.rtc_apb_clock_at_wfi, "G4 RTCAPBEN set before RTC access");
#endif
    EXPECT(g_system_init_calls == 0u, "SystemInit not called after STOP");
    EXPECT(g_scb.vtor() == 0x08020000u, "SCB->VTOR preserved across STOP");

    EXPECT(!g_scb.sleepdeep(), "SLEEPDEEP cleared after STOP");
    EXPECT(!g_nvic.enabled(RTC_WKUP_IRQn), "RTC_WKUP IRQ disabled after STOP");
    EXPECT(!g_nvic.pending(RTC_WKUP_IRQn), "RTC_WKUP pending cleared after STOP");
    EXPECT(!g_exti.enabled(RTC_WAKEUP_EXTI_LINE),
           "RTC wakeup EXTI line masked after STOP");
    EXPECT(!g_exti.pending(RTC_WAKEUP_EXTI_LINE),
           "EXTI wakeup flag cleared after STOP");
    EXPECT(!g_exti.rising(RTC_WAKEUP_EXTI_LINE),
           "RTC wakeup EXTI line rising edge disabled after STOP");
    EXPECT((g_rtc.cr() & (RTC_CR_WUTE | RTC_CR_WUTIE)) == 0u,
           "RTC wakeup timer disabled after STOP");
    EXPECT(g_rtc.wutf() == 0u, "RTC wakeup flag cleared after STOP");
    EXPECT(!g_rtc.unlocked(), "RTC write protection restored after STOP");
}

inline void test_wakeup_timer_rounding() noexcept {
    reset_all();
    g_rtc.set_ssr(255u);
    const uint32_t once = embed::platform::power_deep_sleep(1000u);
    EXPECT(once == 1000u, "1 s deep sleep reports actual elapsed ms");
    EXPECT(!g_core.stuck_in_stop, "1 s wakeup source armed");
    EXPECT(g_core.wutr_at_wfi == 0u, "1 s sleep programs WUTR=0");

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

inline void test_clock_restore_with_hse_pll() noexcept {
    reset_all();
    g_rtc.set_ssr(255u);
    const uint32_t pllcfgr = 0x24003010u;
#if defined(MCFRAME_SOC_STM32G4)
    const uint32_t cfgr = RCC_CFGR_SW_PLL | (0x5u << 4) | (0x4u << 8) | (0x4u << 11);
    constexpr uint32_t kClockHz = 170000000u;
#else
    const uint32_t cfgr = RCC_CFGR_SW_PLL | (0x5u << 4) | (0x4u << 10) | (0x4u << 13);
    constexpr uint32_t kClockHz = 168000000u;
#endif
    const uint32_t acr = 0x5u;
    g_rcc.regs.CR = RCC_CR_HSION | RCC_CR_HSEON | RCC_CR_PLLON;
    g_rcc.regs.PLLCFGR = pllcfgr;
    g_rcc.regs.CFGR = cfgr;
    g_flash.regs.ACR = acr;
    SystemCoreClock = kClockHz;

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
    EXPECT(SystemCoreClock == kClockHz, "SystemCoreClock restored");
}

inline void test_clock_restore_without_hse() noexcept {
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

inline void test_rtc_lse_prescaler() noexcept {
    reset_all();
    MCFRAME_RTC_BKP(0) = 0x4D43u;
    const embed::Status st = embed::stm32f4g4::rtc::backend().init();
    EXPECT(st == embed::Status::Ok, "LSE RTC init succeeds (magic from backup)");
    EXPECT((g_rcc.bdcr() & RCC_BDCR_RTCSEL) == (1u << 8),
           "RTC source selected as LSE");
    EXPECT(g_rtc.prer() == ((127u << 16) | 255u),
           "LSE prescaler is 32768 Hz (128*256)");
    EXPECT((g_rcc.bdcr() & RCC_BDCR_RTCEN) != 0u, "RTCEN set for LSE");
#if defined(MCFRAME_SOC_STM32G4)
    EXPECT((g_pwr.cr1() & PWR_CR_DBP) != 0u, "G4 DBP set by RTC init");
    EXPECT((g_rcc.regs.APB1ENR & RCC_APB1ENR_RTCAPBEN) != 0u,
           "G4 RTCAPB clock enabled by RTC init");
    EXPECT(MCFRAME_RTC_BKP(0) == 0x4D43u, "G4 TAMP BKP0R preserved");
#endif
}

inline void test_rtc_lsi_prescaler() noexcept {
    reset_all();
    g_rcc.lse_present = false;
    MCFRAME_RTC_BKP(0) = 0x4D43u;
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

inline void test_rtc_hse_source_rejected() noexcept {
    reset_all();
    g_rcc.regs.BDCR = (3u << 8);
    const embed::Status st = embed::stm32f4g4::rtc::backend().init();
    EXPECT(st == embed::Status::HardwareError, "HSE RTC source is unsupported");
    EXPECT((g_rcc.bdcr() & RCC_BDCR_RTCEN) == 0u,
           "RTCEN stays clear for unsupported HSE source");
}

inline void test_rtc_uninitialized() noexcept {
    reset_all();
    const embed::Status st = embed::stm32f4g4::rtc::backend().init();
    EXPECT(st == embed::Status::TimeNotSynced,
           "RTC without backup magic is not synced");
}

inline void test_rtc_read_midnight_consistent() noexcept {
    reset_all();
    MCFRAME_RTC_BKP(0) = 0x4D43u;
    // 2024-12-31 23:59:59 (вторник). Переход на 2025-01-01 (среда).
    g_rtc.set_calendar(0x00235959u, 0x24120231u);
    g_rtc.arm_midnight_rollover(0x25010301u);
    uint64_t epoch = 0u;
    const embed::Status st = embed::stm32f4g4::rtc::backend().read(epoch);
    EXPECT(st == embed::Status::Ok, "midnight RTC read succeeds");
    EXPECT(epoch == 1735689600ull,
           "midnight rollover yields coherent 2025-01-01 00:00:00, not stale TR");
}

inline void test_zero_timeout() noexcept {
    reset_all();
    const uint32_t slept = embed::platform::power_deep_sleep(0u);
    EXPECT(slept == 0u, "zero timeout does not sleep");
    EXPECT(g_core.wfi_calls == 0u, "zero timeout does not enter WFI");
    EXPECT(g_core.deep_wfi_calls == 0u, "zero timeout does not enter STOP");
    EXPECT(!g_rtc.wake_enabled(), "zero timeout leaves wakeup timer disabled");
}

inline void test_non_rtc_wakeup() noexcept {
    reset_all();
    g_rtc.set_ssr(255u);
    g_core.wake_without_rtc = true;
    const uint32_t slept = embed::platform::power_deep_sleep(5000u);
    EXPECT(slept == 0u, "non-RTC wakeup reports 0 elapsed time");
    EXPECT(!g_core.stuck_in_stop, "non-RTC wakeup still armed sources");
    EXPECT(!g_nvic.enabled(RTC_WKUP_IRQn), "non-RTC path disables RTC_WKUP IRQ");
    EXPECT(!g_exti.enabled(RTC_WAKEUP_EXTI_LINE),
           "non-RTC path masks wakeup EXTI line");
    EXPECT(!g_exti.pending(RTC_WAKEUP_EXTI_LINE),
           "non-RTC path clears wakeup EXTI flag");
    EXPECT(!g_exti.rising(RTC_WAKEUP_EXTI_LINE),
           "non-RTC path clears wakeup EXTI RTSR");
    EXPECT((g_rtc.cr() & (RTC_CR_WUTE | RTC_CR_WUTIE)) == 0u,
           "non-RTC path disables wakeup timer");
    EXPECT(g_rtc.wutf() == 0u, "non-RTC path clears WUTF");
    EXPECT(!g_rtc.unlocked(), "non-RTC path restores RTC write protection");
}

inline bool startup_vector_ok(const std::string& path) {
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

inline void test_rtc_wakeup_handler_and_vectors() noexcept {
    reset_all();
    g_rtc.fire_wakeup();
    g_exti.raise(RTC_WAKEUP_EXTI_LINE);
    RTC_WKUP_IRQHandler();
    EXPECT(g_rtc.wutf() == 0u, "RTC_WKUP handler clears RTC WUTF");
    EXPECT(!g_exti.pending(RTC_WAKEUP_EXTI_LINE),
           "RTC_WKUP handler clears EXTI wakeup pending");

    const std::string self = __FILE__;
    const std::size_t slash = self.find_last_of('/');
    const std::string root =
        (slash == std::string::npos) ? std::string("../..")
                                      : self.substr(0, slash) + "/../..";
#if defined(MCFRAME_SOC_STM32G4)
    const std::string startup = root + "/src/platforms/stm32g4/startup_stm32g4.s";
#else
    const std::string startup = root + "/src/platforms/stm32f4/startup_stm32f4.s";
#endif
    EXPECT(startup_vector_ok(startup),
           "vector: IRQ1=PVD, IRQ3=RTC_WKUP, rest aligned");
}

inline void test_iwdg_prescaler_selection() noexcept {
    const embed::platform::WatchdogOps& wd = embed::platform::kWatchdogOps;
    EXPECT(wd.closest_timeout_ms(0u) == 0u, "IWDG 0 ms unsupported");
    EXPECT(wd.closest_timeout_ms(512u) == 512u, "IWDG 512 ms boundary");
    EXPECT(wd.closest_timeout_ms(513u) == 513u, "IWDG 513 ms moves to next prescaler");
    EXPECT(wd.closest_timeout_ms(5000u) == 5000u, "IWDG 5 s");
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

inline void test_reset_cause_flags() noexcept {
    const embed::platform::WatchdogOps& wd = embed::platform::kWatchdogOps;
    reset_all();
    g_rcc.regs.CSR = RCC_CSR_LPWRRSTF;
    uint32_t cause = wd.read_reset_cause();
    EXPECT((cause & static_cast<uint32_t>(embed::platform::ResetCause::LowPower)) != 0u,
           "LPWRRSTF bit 31 -> LowPower");
#if defined(MCFRAME_SOC_STM32G4)
    EXPECT((g_rcc.csr() & RCC_CSR_RMVF) != 0u, "G4 RMVF is bit 23");
    EXPECT(RCC_CSR_RMVF == (1u << 23), "G4 RMVF is bit 23");
#else
    EXPECT((g_rcc.csr() & RCC_CSR_RMVF) != 0u, "F4 RMVF is bit 24");
    EXPECT(RCC_CSR_RMVF == (1u << 24), "F4 RMVF is bit 24");
#endif
    EXPECT(RCC_CSR_LPWRRSTF == (1u << 31), "LPWRRSTF is bit 31");

    reset_all();
#if defined(MCFRAME_SOC_STM32G4)
    g_rcc.regs.CSR = RCC_CSR_PORRSTF;   // на G4 bit 27 — BORRSTF
    cause = wd.read_reset_cause();
    EXPECT((cause & static_cast<uint32_t>(embed::platform::ResetCause::PowerOn)) != 0u,
           "G4 BORRSTF bit 27 -> PowerOn");
#else
    g_rcc.regs.CSR = RCC_CSR_IWDGRSTF;
    cause = wd.read_reset_cause();
    EXPECT((cause & static_cast<uint32_t>(
                        embed::platform::ResetCause::IndependentWatchdog)) != 0u,
           "F4 IWDGRSTF -> IndependentWatchdog");
#endif
}

inline int run_power_tests(const char* name) noexcept {
    test_wakeup_source();
    test_wakeup_timer_rounding();
    test_clock_restore_with_hse_pll();
    test_clock_restore_without_hse();
    test_rtc_lse_prescaler();
    test_rtc_lsi_prescaler();
    test_rtc_hse_source_rejected();
    test_rtc_uninitialized();
    test_rtc_read_midnight_consistent();
    test_zero_timeout();
    test_non_rtc_wakeup();
    test_rtc_wakeup_handler_and_vectors();
    test_iwdg_prescaler_selection();
    test_reset_cause_flags();
    if (g_failures != 0) {
        std::printf("%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("%s: OK\n", name);
    return 0;
}

} // namespace embed::test

#endif // MCFRAME_M4_POWER_TEST_HARNESS
