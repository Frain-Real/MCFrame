#pragma once
// Программная модель регистров STM32F103 для host-тестов HAL (MCFRAME_STM32_REGS_FAKE).
#include "stm32f10x.h"
#include "core_cm3.h"

#include "os/common.hpp"

namespace embed::test {

// Reg<Owner>: чтение/запись уходят в модель периферии, включая побочные эффекты.
template <typename Owner>
class Reg {
public:
    void bind(Owner& owner, uint8_t index) noexcept {
        owner_ = &owner;
        index_ = index;
    }

    Reg& operator=(uint32_t value) noexcept { return assign(value); }

    /// |= и &= работают как на железе (чтение, затем запись); шаблон из-за типов масок CMSIS.
    template <typename T>
    Reg& operator|=(T value) noexcept {
        return assign(read() | static_cast<uint32_t>(value));
    }

    template <typename T>
    Reg& operator&=(T value) noexcept {
        return assign(read() & static_cast<uint32_t>(value));
    }

    operator uint32_t() const noexcept { return read(); }

private:
    uint32_t read() const noexcept {
        return (owner_ != nullptr) ? owner_->onRegRead(index_) : 0u;
    }

    Reg& assign(uint32_t value) noexcept {
        if (owner_ != nullptr) owner_->onRegWrite(index_, value);
        return *this;
    }

    Owner*  owner_ = nullptr;
    uint8_t index_ = 0u;
};

class NvicModel {
public:
    /// Запись в ISER включает прерывание, запись в ICER — выключает.
    class WrReg {
    public:
        void bind(NvicModel& owner, uint8_t index, bool set) noexcept {
            owner_ = &owner;
            index_ = index;
            set_   = set;
        }
        uint32_t operator=(uint32_t value) noexcept {
            if (owner_ != nullptr) owner_->write(index_, value, set_);
            return value;
        }

    private:
        NvicModel* owner_ = nullptr;
        uint8_t    index_ = 0u;
        bool       set_   = true;
    };

    struct Regs {
        WrReg ISER[8];
        WrReg ICER[8];
    } regs;

    NvicModel() noexcept {
        for (uint8_t i = 0u; i < 8u; ++i) {
            regs.ISER[i].bind(*this, i, true);
            regs.ICER[i].bind(*this, i, false);
        }
    }

    /// Разрешено ли прерывание в NVIC (для Async/Dma выставляется, для Polling снимается).
    bool enabled(uint32_t irqn) const noexcept {
        return (iser_[irqn >> 5u] & (1UL << (irqn & 0x1Fu))) != 0u;
    }

    void reset() noexcept {
        for (auto& r : iser_) r = 0u;
    }

private:
    void write(uint8_t index, uint32_t value, bool set) noexcept {
        if (index >= 8u) return;
        if (set) iser_[index] |= value;
        else     iser_[index] &= ~value;
    }

    uint32_t iser_[8]{};
};

// RCC: модель выставляет HSIRDY/HSERDY/PLLRDY/LSERDY/LSIRDY и SWS вслед за SW.
class RccModel {
public:
    enum : uint8_t {
        kCr = 0u, kCfgr, kCir, kApb2Rstr, kApb1Rstr,
        kAhbenr, kApb2enr, kApb1enr, kBdcr, kCsr, kRegCount
    };

    struct Regs {
        Reg<RccModel> CR, CFGR, CIR, APB2RSTR, APB1RSTR;
        Reg<RccModel> AHBENR, APB2ENR, APB1ENR, BDCR, CSR;
    } regs;

    RccModel() noexcept {
        regs.CR.bind(*this, kCr);
        regs.CFGR.bind(*this, kCfgr);
        regs.CIR.bind(*this, kCir);
        regs.APB2RSTR.bind(*this, kApb2Rstr);
        regs.APB1RSTR.bind(*this, kApb1Rstr);
        regs.AHBENR.bind(*this, kAhbenr);
        regs.APB2ENR.bind(*this, kApb2enr);
        regs.APB1ENR.bind(*this, kApb1enr);
        regs.BDCR.bind(*this, kBdcr);
        regs.CSR.bind(*this, kCsr);
    }

    uint32_t onRegRead(uint8_t index) noexcept;
    void     onRegWrite(uint8_t index, uint32_t value) noexcept;

    void reset() noexcept;

    /// Частота SYSCLK (SystemCoreClockUpdate).
    uint32_t sysclk_hz() const noexcept;
    /// Источник SYSCLK выбран (SWS).
    uint32_t sws() const noexcept;
    bool lse_selected() const noexcept;
    bool lsi_enabled() const noexcept;

private:
    uint32_t val_[kRegCount]{};
};

class PwrModel {
public:
    enum : uint8_t { kCr = 0u, kCsr, kRegCount };

    struct Regs {
        Reg<PwrModel> CR, CSR;
    } regs;

    PwrModel() noexcept {
        regs.CR.bind(*this, kCr);
        regs.CSR.bind(*this, kCsr);
    }

    uint32_t onRegRead(uint8_t index) noexcept {
        return (index < kRegCount) ? val_[index] : 0u;
    }
    void onRegWrite(uint8_t index, uint32_t value) noexcept {
        if (index < kRegCount) val_[index] = value;
    }

    void reset() noexcept { for (auto& v : val_) v = 0u; }

    uint32_t cr() const noexcept { return val_[kCr]; }
    bool low_power_regulator() const noexcept { return (val_[kCr] & PWR_CR_LPDS) != 0u; }
    bool power_down_deepsleep() const noexcept { return (val_[kCr] & PWR_CR_PDDS) != 0u; }

private:
    uint32_t val_[kRegCount]{};
};

struct FlashModel {
    struct Regs {
        volatile uint32_t ACR, KEYR, OPTKEYR, SR, CR, AR;
    } regs;

    void reset() noexcept { regs.ACR = 0u; }
    /// Число wait states в LATENCY.
    uint32_t latency() const noexcept { return regs.ACR & FLASH_ACR_LATENCY; }
};

// RTC: PRL/CNT/ALR пишутся только в режиме конфигурации (CNF в CRL) — как на железе.
class RtcModel {
public:
    enum : uint8_t {
        kCrl = 0u, kCrh, kPrlh, kPrll, kDivh, kDivl,
        kCnth, kCntl, kAlrh, kAlrl, kRegCount
    };

    struct Regs {
        Reg<RtcModel> CRL, CRH, PRLH, PRLL, DIVH, DIVL, CNTH, CNTL, ALRH, ALRL;
    } regs;

    RtcModel() noexcept {
        regs.CRL.bind(*this, kCrl);
        regs.CRH.bind(*this, kCrh);
        regs.PRLH.bind(*this, kPrlh);
        regs.PRLL.bind(*this, kPrll);
        regs.DIVH.bind(*this, kDivh);
        regs.DIVL.bind(*this, kDivl);
        regs.CNTH.bind(*this, kCnth);
        regs.CNTL.bind(*this, kCntl);
        regs.ALRH.bind(*this, kAlrh);
        regs.ALRL.bind(*this, kAlrl);
    }

    uint32_t onRegRead(uint8_t index) noexcept;
    void     onRegWrite(uint8_t index, uint32_t value) noexcept;

    void reset() noexcept;

    /// Счётчик дошёл до будильника; без запрограммированного будильника пробуждения не будет.
    bool fireAlarm() noexcept;
    /// Продвинуть счётчик (тест управляет временем сам).
    void advanceSeconds(uint32_t seconds) noexcept { counter_ += seconds; }
    /// Задать фазу внутри секунды: значение, которое читается из RTC_DIV.
    void setDivider(uint32_t divider) noexcept { divider_ = divider & 0xFFFFFu; }

    uint32_t counter() const noexcept { return counter_; }
    uint32_t alarm() const noexcept { return alarm_; }
    uint32_t divider() const noexcept { return divider_; }
    bool     alarm_programmed() const noexcept { return alarm_programmed_; }
    bool     alarm_fired() const noexcept { return alarm_fired_; }
    /// Имитировать задержавшийся ALRF (например, после сброса ядра в STOP).
    void     raiseAlarmFlag() noexcept { alarm_fired_ = true; }
    bool     config_mode() const noexcept { return config_mode_; }
    uint32_t prescaler() const noexcept { return prescaler_; }
    bool     prescaler_set() const noexcept { return prescaler_set_; }
    bool     alarm_irq_enabled() const noexcept { return (val_[kCrh] & RTC_CRH_ALRIE) != 0u; }

private:
    uint32_t val_[kRegCount]{};
    uint32_t counter_ = 0u;
    uint32_t alarm_ = 0u;
    uint32_t prescaler_ = 0u;
    uint32_t divider_ = 0u;
    bool     prescaler_set_ = false;
    bool     alarm_programmed_ = false;
    bool     alarm_fired_ = false;
    bool     config_mode_ = false;
};

class ExtiModel {
public:
    enum : uint8_t { kImr = 0u, kEmr, kRtsr, kFtsr, kSwier, kPr, kRegCount };

    struct Regs {
        Reg<ExtiModel> IMR, EMR, RTSR, FTSR, SWIER, PR;
    } regs;

    ExtiModel() noexcept {
        regs.IMR.bind(*this, kImr);
        regs.EMR.bind(*this, kEmr);
        regs.RTSR.bind(*this, kRtsr);
        regs.FTSR.bind(*this, kFtsr);
        regs.SWIER.bind(*this, kSwier);
        regs.PR.bind(*this, kPr);
    }

    uint32_t onRegRead(uint8_t index) noexcept;
    void     onRegWrite(uint8_t index, uint32_t value) noexcept;

    void reset() noexcept { for (auto& v : val_) v = 0u; pending_ = 0u; }

    /// Линия разрешена как источник пробуждения из STOP.
    bool masked(uint32_t line) const noexcept { return (val_[kImr] & (1u << line)) != 0u; }
    /// Флаг запроса линии (запись 1 в PR снимает).
    bool pending(uint32_t line) const noexcept { return (pending_ & (1u << line)) != 0u; }

    void raise(uint32_t line) noexcept { pending_ |= (1u << line); }

private:
    uint32_t val_[kRegCount]{};
    uint32_t pending_ = 0u;
};

// IWDG: PR/RLR пишутся только после ключа 0x5555; PVU/RVU снимаются не мгновенно.
class IwdgModel {
public:
    enum : uint8_t { kKr = 0u, kPr, kRlr, kSr, kRegCount };

    struct Regs {
        Reg<IwdgModel> KR, PR, RLR, SR;
    } regs;

    IwdgModel() noexcept {
        regs.KR.bind(*this, kKr);
        regs.PR.bind(*this, kPr);
        regs.RLR.bind(*this, kRlr);
        regs.SR.bind(*this, kSr);
        reset();
    }

    uint32_t onRegRead(uint8_t index) noexcept;
    void     onRegWrite(uint8_t index, uint32_t value) noexcept;

    void reset() noexcept;

    bool     started() const noexcept { return started_; }
    bool     write_access() const noexcept { return write_access_; }
    uint32_t prescaler() const noexcept { return pr_; }
    uint32_t reload() const noexcept { return rlr_; }
    uint32_t start_keys() const noexcept { return start_keys_; }
    uint32_t reload_keys() const noexcept { return reload_keys_; }
    uint32_t sr_polls() const noexcept { return sr_polls_; }

    /// Таймаут пары (PR, RLR) при частоте LSI hz: (4 × 2^PR × RLR) / f.
    uint32_t timeout_ms_at(uint32_t lsi_hz) const noexcept;

private:
    bool     started_      = false;
    bool     write_access_ = false;
    bool     pending_      = false;   ///< PVU/RVU: запись ещё «применяется»
    uint8_t  sr_reads_     = 0u;
    uint32_t pr_  = 0u;
    uint32_t rlr_ = 0u;
    uint32_t start_keys_  = 0u;
    uint32_t reload_keys_ = 0u;
    uint32_t sr_polls_    = 0u;
};

// BKP: запись разрешена только при DBP=1 в PWR_CR — как на железе.
class BkpModel {
public:
    enum : uint8_t { kDr1 = 0u, kDrCount = 10u };

    struct Regs {
        Reg<BkpModel> DR1, DR2, DR3, DR4, DR5;
        Reg<BkpModel> DR6, DR7, DR8, DR9, DR10;
    } regs;

    BkpModel() noexcept {
        regs.DR1.bind(*this, 0u);
        regs.DR2.bind(*this, 1u);
        regs.DR3.bind(*this, 2u);
        regs.DR4.bind(*this, 3u);
        regs.DR5.bind(*this, 4u);
        regs.DR6.bind(*this, 5u);
        regs.DR7.bind(*this, 6u);
        regs.DR8.bind(*this, 7u);
        regs.DR9.bind(*this, 8u);
        regs.DR10.bind(*this, 9u);
    }

    uint32_t onRegRead(uint8_t index) noexcept {
        return (index < kDrCount) ? val_[index] : 0u;
    }
    void onRegWrite(uint8_t index, uint32_t value) noexcept {
        if (index >= kDrCount) return;
        // Без DBP запись игнорируется.
        if (!write_allowed()) return;
        val_[index] = value & 0xFFFFu;
    }

    /// Установлено ли разрешение записи в резервную область.
    static bool write_allowed() noexcept;

    void reset() noexcept { for (auto& v : val_) v = 0u; }
    uint16_t value(uint32_t index) const noexcept {
        return (index < kDrCount) ? static_cast<uint16_t>(val_[index]) : 0u;
    }

private:
    uint32_t val_[kDrCount]{};
};

struct ScbModel {
    struct Regs {
        volatile uint32_t CPUID, ICSR, VTOR, AIRCR, SCR, CCR, SHPR[12], SHCSR, CFSR;
    } regs;

    void reset() noexcept { regs.SCR = 0u; }
    bool sleepdeep() const noexcept {
        return (regs.SCR & SCB_SCR_SLEEPDEEP_Msk) != 0u;
    }
};

struct SysTickModel {
    struct Regs {
        volatile uint32_t CTRL, LOAD, VAL, CALIB;
    } regs;

    void reset() noexcept { regs.CTRL = 0u; regs.LOAD = 0u; regs.VAL = 0u; }
    bool running() const noexcept { return (regs.CTRL & SysTick_CTRL_ENABLE_Msk) != 0u; }
};

/// Модель инструкций ядра: считает входы в сон, чтобы тест проверял факт остановки.
struct CoreModel {
    uint32_t wfi_calls      = 0u;   ///< любые входы в сон
    uint32_t deep_wfi_calls = 0u;   ///< входы в сон при выставленном SLEEPDEEP
    uint32_t dsb_calls      = 0u;
    /// Ядро вошло в STOP без вооружённого источника — на железе не проснулось бы.
    bool     stuck_in_stop  = false;
    /// Шёл ли системный тик в момент остановки (для STOP обязан быть false).
    bool     systick_running_at_deep_wfi = false;
    /// Разрешено ли прерывание будильника RTC в NVIC в момент остановки.
    bool     alarm_irq_enabled_at_wfi = false;
    /// Старые флаги ALRF/EXTI17 в момент входа в STOP (должны быть уже сняты).
    bool     alarm_flag_at_deep_wfi = false;
    bool     exti_pending_at_deep_wfi = false;
    /// Глубина критической секции в момент остановки (прерывание не должно исполниться).
    uint32_t critical_depth_at_deep_wfi = 0u;

    void reset() noexcept {
        wfi_calls = deep_wfi_calls = dsb_calls = 0u;
        stuck_in_stop = false;
        systick_running_at_deep_wfi = false;
        alarm_irq_enabled_at_wfi = false;
        alarm_flag_at_deep_wfi = false;
        exti_pending_at_deep_wfi = false;
        critical_depth_at_deep_wfi = 0u;
    }
};

// Глобальные модели: USART1/I2C1 объявлены ниже.

class UsartModel {
public:
    enum : uint8_t {
        kSr = 0u, kDr, kBrr, kCr1, kCr2, kCr3, kGtpr, kRegCount
    };

    struct Regs {
        Reg<UsartModel> SR, DR, BRR, CR1, CR2, CR3, GTPR;
    } regs;

    static constexpr Size kFifo = 64u;

    UsartModel() noexcept { reset(); }

    void reset() noexcept;

    uint32_t onRegRead(uint8_t index) noexcept;
    void     onRegWrite(uint8_t index, uint32_t value) noexcept;

    /// Байт пришёл в приёмник; если DR занят — ORE.
    void feedByte(uint8_t b) noexcept;
    void feed(const void* data, Size len) noexcept;

    /// Линия замолчала (IDLE) — конец пачки.
    void leaveIdle() noexcept;
    /// Было ли чтение DR, пока активен DMA-RX (драйвер не должен этого делать).
    bool drReadWhileDmaActive() const noexcept { return dr_read_while_dma_; }

    /// Один шаг передатчика: DR -> сдвиговый регистр -> линия.
    void tick() noexcept;

    /// Аппаратная ошибка приёма (ORE/FE/NE).
    void injectRxError(uint32_t sr_flags) noexcept {
        sr_ |= sr_flags;
    }

    Size txLen() const noexcept { return tx_len_; }
    const uint8_t* txBytes() const noexcept { return tx_; }
    bool irqPending() const noexcept;
    bool txReady() const noexcept { return (sr_ & USART_SR_TXE) != 0u; }
    bool rxReady() const noexcept { return (sr_ & USART_SR_RXNE) != 0u; }
    /// Разрешены ли DMA-запросы передатчика/приёмника (DMAT/DMAR в CR3).
    bool dmaTxEnabled() const noexcept { return (val_[kCr3] & USART_CR3_DMAT) != 0u; }
    bool dmaRxEnabled() const noexcept { return (val_[kCr3] & USART_CR3_DMAR) != 0u; }
    /// Был ли потерян байт из-за переполнения приёмника (диагностика тестов).
    bool overflowed() const noexcept { return overflow_; }

    /// DMA положил байт в DR; false — TXE снят.
    bool dmaPush(uint8_t b) noexcept;
    /// DMA забрал байт из DR; false — RXNE снят.
    bool dmaPop(uint8_t& b) noexcept;

    /// Продвигать «железо» при каждом чтении SR (нужно для Polling).
    bool auto_tick = false;

private:
    void deliverRx() noexcept;

    uint32_t sr_  = 0u;
    uint32_t val_[kRegCount]{};

    uint8_t rx_[kFifo]{};
    Size    rx_len_ = 0u;
    Size    rx_pos_ = 0u;

    uint8_t tx_[kFifo]{};
    Size    tx_len_ = 0u;

    uint8_t tx_hold_  = 0u;      // байт в DR
    uint8_t tx_shift_ = 0u;      // байт в сдвиговом регистре
    bool    hold_valid_  = false;
    bool    shift_valid_ = false;
    bool    overflow_    = false;   // для диагностики тестов
    bool    dr_read_while_dma_ = false;
};

class I2cModel {
public:
    enum : uint8_t {
        kCr1 = 0u, kCr2, kOar1, kOar2, kDr, kSr1, kSr2, kCcr, kTrise, kRegCount
    };

    struct Regs {
        Reg<I2cModel> CR1, CR2, OAR1, OAR2, DR, SR1, SR2, CCR, TRISE;
    } regs;

    static constexpr unsigned kMaxDevices = 4u;
    static constexpr Size     kRegs       = 32u;

    I2cModel() noexcept { reset(); }

    void reset() noexcept;

    uint32_t onRegRead(uint8_t index) noexcept;
    void     onRegWrite(uint8_t index, uint32_t value) noexcept;

    /// Устройство на шине: запись адреса регистра, затем значения; чтение — с последнего адреса.
    bool registerDevice(uint8_t address) noexcept;

    /// Шина «залипла»: START не отрабатывает, вместо SB — ошибка шины.
    void setBusStuck(bool stuck) noexcept { bus_stuck_ = stuck; }

    /// Ошибка шины (BERR) в следующей операции.
    void injectBusError() noexcept { sr1_ |= I2C_SR1_BERR; }

    /// Один шаг обмена: продвигает байт через DR <-> сдвиговый регистр.
    void tick() noexcept;

    bool irqEvPending() const noexcept;
    bool irqErPending() const noexcept;
    bool txReady() const noexcept { return (sr1_ & I2C_SR1_TXE) != 0u; }
    bool rxReady() const noexcept { return (sr1_ & I2C_SR1_RXNE) != 0u; }
    bool dmaEnabled() const noexcept {
        return (val_[kCr2] & I2C_CR2_DMAEN) != 0u;
    }
    uint8_t deviceReg(unsigned index) const noexcept {
        return (index < kRegs) ? dev_regs_[index] : 0u;
    }
    void setDeviceReg(unsigned index, uint8_t value) noexcept {
        if (index < kRegs) dev_regs_[index] = value;
    }
    uint8_t lastReg() const noexcept { return last_reg_; }
    /// Задать «последний адрес регистра».
    void setLastReg(uint8_t reg) noexcept { last_reg_ = static_cast<uint8_t>(reg % kRegs); }
    /// Сколько STOP было сгенерировано.
    unsigned stopCount() const noexcept { return stop_count_; }

    bool dmaPush(uint8_t b) noexcept;
    bool dmaPop(uint8_t& b) noexcept;

private:
    enum class Bus : uint8_t {
        Idle = 0,
        Started,
        AddrTx,
        AddrRx,
        Tx,
        Rx,
        RxTail,
    };

    bool slavePresent(uint8_t address) const noexcept;
    void serveRxByte() noexcept;
    void applySlaveWrites() noexcept;
    void finishStop() noexcept;

    uint32_t val_[kRegCount]{};
    uint32_t sr1_ = 0u;
    uint32_t sr2_ = 0u;
    bool     sr1_read_ = false;

    Bus bus_ = Bus::Idle;
    bool bus_stuck_ = false;

    struct Device {
        uint8_t address = 0u;
        bool    present = false;
    };
    Device  devices_[kMaxDevices]{};

    uint8_t dev_regs_[kRegs]{};
    uint8_t last_reg_ = 0u;

    uint8_t tx_buf_[16]{};      // что ведомый принял в текущей транзакции
    Size    tx_buf_len_ = 0u;

    uint8_t rx_byte_ = 0u;
    Size    rx_index_ = 0u;

    bool     hold_  = false;    // байт в DR
    bool     shift_ = false;    // байт в сдвиговом регистре
    unsigned stop_count_ = 0u;
};

extern UsartModel g_usart1;
extern UsartModel g_usart2;
extern UsartModel g_usart3;
extern I2cModel   g_i2c1;
extern RccModel   g_rcc;
extern NvicModel  g_nvic;
extern PwrModel   g_pwr;
extern IwdgModel  g_iwdg;
extern BkpModel   g_bkp;
extern FlashModel g_flash;
extern RtcModel   g_rtc;
extern ExtiModel  g_exti;
extern ScbModel   g_scb;
extern SysTickModel g_systick;
extern CoreModel  g_core;

/// Заглушки ядра: на хосте __WFI/__DSB заменяются вызовами модели.
void fakeWfi() noexcept;
void fakeDsb() noexcept;
void fakeIsb() noexcept;

/// Полный сброс «железа» между тестами.
void fakeReset() noexcept;

/// Сброс МКУ как на железе: BKP сохраняется, в RCC_CSR появляется POR.
void fakeResetKeepBackup() noexcept;

}

#undef USART1
#undef USART2
#undef USART3
#undef I2C1
#undef RCC
#undef GPIOA
#undef GPIOB
#undef SPI1
#undef TIM2

// Phase 3: модели GPIO/SPI/TIM — только раскладка конфигурационных регистров.
static ::GPIO_TypeDef g_gpio_a{};
static ::GPIO_TypeDef g_gpio_b{};
static ::SPI_TypeDef  g_spi1{};
static ::TIM_TypeDef  g_tim2{};

#define GPIOA (&::g_gpio_a)
#define GPIOB (&::g_gpio_b)
#define SPI1  (&::g_spi1)
#define TIM2  (&::g_tim2)
#undef NVIC
#undef PWR
#undef RTC
#undef EXTI
#undef FLASH
#undef SCB
#undef SysTick
#undef IWDG
#undef BKP

#define USART1 (&::embed::test::g_usart1.regs)
#define USART2 (&::embed::test::g_usart2.regs)
#define USART3 (&::embed::test::g_usart3.regs)
#define I2C1   (&::embed::test::g_i2c1.regs)
#define RCC    (&::embed::test::g_rcc.regs)
#define NVIC   (&::embed::test::g_nvic.regs)
#define PWR    (&::embed::test::g_pwr.regs)
#define RTC    (&::embed::test::g_rtc.regs)
#define EXTI   (&::embed::test::g_exti.regs)
#define FLASH  (&::embed::test::g_flash.regs)
#define SCB    (&::embed::test::g_scb.regs)
#define SysTick (&::embed::test::g_systick.regs)
#define IWDG   (&::embed::test::g_iwdg.regs)
#define BKP    (&::embed::test::g_bkp.regs)

// Подмена __WFI/__DSB/__ISB вызовами модели: тест видит факт остановки ядра.
#define __WFI() ::embed::test::fakeWfi()
#define __DSB() ::embed::test::fakeDsb()
#define __ISB() ::embed::test::fakeIsb()
