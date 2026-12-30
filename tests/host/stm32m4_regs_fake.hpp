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
