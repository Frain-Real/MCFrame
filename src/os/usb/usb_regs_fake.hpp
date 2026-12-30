// os/usb/usb_regs_fake.hpp
#pragma once
// Тестовый двойник регистров для USB HAL STM32F4 OTG FS и STM32G4 USB FS.
//
// Драйверы подключают этот заголовок при MCFRAME_USB_REGS_FAKE=1 вместо
// stm32m4_min.h, а tests/test_usb.cpp собирает .cpp драйверов в свой TU и
// управляет «железом» через embed::usb::fake::*. В production-сборке
// заголовок не используется.
#include <cstdint>
#include <cstring>

namespace embed::usb::fake {

// ---------------------------------------------------------------- F4 OTG FS
constexpr uint32_t kOtgRegsWords = 0x400u;   // offsets 0x000..0xFFF
constexpr uint32_t kOtgEpCount = 4u;
constexpr uint32_t kOtgFifoSize = 64u;
constexpr uint32_t kOtgLogSize = 4096u;
constexpr uint32_t kOtgRxQueue = 32u;

inline uint32_t g_otg[kOtgRegsWords];
inline uint8_t g_otg_tx_fifo[kOtgEpCount][kOtgFifoSize];
inline uint32_t g_otg_tx_fifo_pos[kOtgEpCount];
inline uint8_t g_otg_tx_log[kOtgEpCount][kOtgLogSize];
inline uint32_t g_otg_tx_log_len[kOtgEpCount];
inline uint32_t g_otg_tx_packets[kOtgEpCount];
inline uint32_t g_otg_out_arms[kOtgEpCount];
// EP0 IN завершается вручную (poll), bulk IN — синхронно внутри ep_write.
inline bool g_otg_auto_tx[kOtgEpCount] = {false, true, true, true};

struct OtgRxEvent {
    uint8_t ep;
    uint8_t pktsts;
    uint8_t len;
    uint8_t data[64];
};
inline OtgRxEvent g_otg_rxq[kOtgRxQueue];
inline uint32_t g_otg_rxq_head;
inline uint32_t g_otg_rxq_tail;
inline uint8_t g_otg_rx_buf[64];
inline uint32_t g_otg_rx_buf_len;
inline uint32_t g_otg_rx_word;

constexpr uint32_t kOtgGrstctl = 0x010u;
constexpr uint32_t kOtgGintsts = 0x014u;
constexpr uint32_t kOtgGrxstsp = 0x020u;
constexpr uint32_t kOtgDiepctl = 0x900u;
constexpr uint32_t kOtgDiepint = 0x908u;
constexpr uint32_t kOtgDieptsiz = 0x910u;
constexpr uint32_t kOtgDoepctl = 0xB00u;
constexpr uint32_t kOtgDoepint = 0xB08u;
constexpr uint32_t kOtgDoeptsiz = 0xB10u;

constexpr uint32_t kOtgGintRxFlvl = 1u << 4;
constexpr uint32_t kOtgGintUsbRst = 1u << 12;
constexpr uint32_t kOtgGintEnumDne = 1u << 13;
constexpr uint32_t kOtgGintIepInt = 1u << 18;
constexpr uint32_t kOtgGintOepInt = 1u << 19;

inline uint32_t otg_reg_value(uint32_t off) noexcept { return g_otg[off >> 2]; }
inline void otg_set_gintsts(uint32_t mask) noexcept { g_otg[kOtgGintsts >> 2] |= mask; }
inline void otg_clear_gintsts(uint32_t mask) noexcept { g_otg[kOtgGintsts >> 2] &= ~mask; }

inline void otg_reset_fake() noexcept {
    std::memset(g_otg, 0, sizeof(g_otg));
    std::memset(g_otg_tx_fifo, 0, sizeof(g_otg_tx_fifo));
    std::memset(g_otg_tx_fifo_pos, 0, sizeof(g_otg_tx_fifo_pos));
    std::memset(g_otg_tx_log, 0, sizeof(g_otg_tx_log));
    std::memset(g_otg_tx_log_len, 0, sizeof(g_otg_tx_log_len));
    std::memset(g_otg_tx_packets, 0, sizeof(g_otg_tx_packets));
    std::memset(g_otg_out_arms, 0, sizeof(g_otg_out_arms));
    for (uint32_t i = 0u; i < kOtgEpCount; ++i) g_otg_auto_tx[i] = (i != 0u);
    std::memset(g_otg_rxq, 0, sizeof(g_otg_rxq));
    g_otg_rxq_head = 0u;
    g_otg_rxq_tail = 0u;
    g_otg_rx_buf_len = 0u;
    g_otg_rx_word = 0u;
}

inline void otg_fifo_write(uint32_t n, uint32_t v) noexcept {
    if (n >= kOtgEpCount) return;
    uint32_t pos = g_otg_tx_fifo_pos[n];
    for (uint32_t b = 0u; b < 4u; ++b) {
        if (pos + b < kOtgFifoSize) {
            g_otg_tx_fifo[n][pos + b] = static_cast<uint8_t>(v >> (8u * b));
        }
    }
    pos += 4u;
    g_otg_tx_fifo_pos[n] = (pos > kOtgFifoSize) ? kOtgFifoSize : pos;
}

inline uint32_t otg_fifo_read(uint32_t n) noexcept {
    if (n != 0u) return 0u;   // RX FIFO читается только через FIFO0
    uint32_t v = 0u;
    for (uint32_t b = 0u; b < 4u; ++b) {
        const uint32_t idx = g_otg_rx_word * 4u + b;
        if (idx < g_otg_rx_buf_len) {
            v |= static_cast<uint32_t>(g_otg_rx_buf[idx]) << (8u * b);
        }
    }
    if (g_otg_rx_word * 4u < g_otg_rx_buf_len) ++g_otg_rx_word;
    return v;
}

inline void otg_push_rx(uint8_t ep, uint8_t pktsts, const uint8_t* data,
                        uint32_t len) noexcept {
    if (g_otg_rxq_tail >= kOtgRxQueue) return;
    OtgRxEvent& ev = g_otg_rxq[g_otg_rxq_tail++];
    ev.ep = ep;
    ev.pktsts = pktsts;
    ev.len = static_cast<uint8_t>(len > sizeof(ev.data) ? sizeof(ev.data) : len);
    if (data != nullptr && ev.len != 0u) std::memcpy(ev.data, data, ev.len);
    g_otg[kOtgGintsts >> 2] |= kOtgGintRxFlvl;
}

inline uint32_t otg_pop_rx() noexcept {
    if (g_otg_rxq_head >= g_otg_rxq_tail) return 0u;
    const OtgRxEvent ev = g_otg_rxq[g_otg_rxq_head++];
    g_otg_rx_buf_len = ev.len;
    std::memcpy(g_otg_rx_buf, ev.data, ev.len);
    g_otg_rx_word = 0u;
    if (g_otg_rxq_head >= g_otg_rxq_tail) {
        g_otg[kOtgGintsts >> 2] &= ~kOtgGintRxFlvl;
    }
    // OUT transfer complete: ядро снимает EPENA и выставляет XFRC у DOEPINT.
    if (ev.pktsts == 3u && ev.ep < kOtgEpCount) {
        g_otg[(0xB00u + ev.ep * 0x20u) >> 2] &= ~(1u << 31);
        g_otg[(0xB08u + ev.ep * 0x20u) >> 2] |= 1u;
        g_otg[kOtgGintsts >> 2] |= (1u << 19);
    }
    return static_cast<uint32_t>(ev.ep) | (static_cast<uint32_t>(ev.len) << 4) |
           (static_cast<uint32_t>(ev.pktsts) << 17);
}

inline void otg_complete_tx(uint8_t ep) noexcept {
    if (ep >= kOtgEpCount) return;
    const uint32_t tsiz = g_otg[(kOtgDieptsiz + ep * 0x20u) >> 2];
    uint32_t size = (ep == 0u) ? (tsiz & 0x7Fu) : (tsiz & 0x7FFFFu);
    if (size > kOtgFifoSize) size = kOtgFifoSize;
    uint32_t log = g_otg_tx_log_len[ep];
    if (log + size > kOtgLogSize) size = (log < kOtgLogSize) ? (kOtgLogSize - log) : 0u;
    if (size != 0u && log < kOtgLogSize) {
        std::memcpy(g_otg_tx_log[ep] + log, g_otg_tx_fifo[ep], size);
        g_otg_tx_log_len[ep] = log + size;
    }
    g_otg_tx_fifo_pos[ep] = 0u;
    ++g_otg_tx_packets[ep];
    g_otg[(kOtgDiepint + ep * 0x20u) >> 2] |= 1u;         // XFRC
    g_otg[(kOtgDiepctl + ep * 0x20u) >> 2] &= ~(1u << 31);
    g_otg[kOtgGintsts >> 2] |= kOtgGintIepInt;
}

inline bool otg_is_ep_reg(uint32_t off, uint32_t base) noexcept {
    if (off < base || off >= base + 0x20u * kOtgEpCount) return false;
    return ((off - base) % 0x20u) == 0u;
}

inline uint32_t otg_read(uint32_t off) noexcept {
    if (off == kOtgGrxstsp) return otg_pop_rx();
    if (off < kOtgRegsWords * 4u) return g_otg[off >> 2];
    return 0u;
}

inline void otg_write(uint32_t off, uint32_t v) noexcept {
    if (off == kOtgGrstctl) {
        g_otg[off >> 2] = (v & ~((1u << 5) | (0x1Fu << 6))) | (1u << 31);
        return;
    }
    if (off == kOtgGintsts) {
        g_otg[off >> 2] &= ~v;
        return;
    }
    if (otg_is_ep_reg(off, kOtgDiepint) || otg_is_ep_reg(off, kOtgDoepint)) {
        g_otg[off >> 2] &= ~v;   // rc_w1
        return;
    }
    if (otg_is_ep_reg(off, kOtgDiepctl)) {
        const uint32_t ep = (off - kOtgDiepctl) / 0x20u;
        g_otg[off >> 2] = v;
        if ((v & (1u << 31)) != 0u && g_otg_auto_tx[ep]) otg_complete_tx(static_cast<uint8_t>(ep));
        return;
    }
    if (otg_is_ep_reg(off, kOtgDoepctl)) {
        const uint32_t ep = (off - kOtgDoepctl) / 0x20u;
        if ((v & (1u << 31)) != 0u) ++g_otg_out_arms[ep];
        g_otg[off >> 2] = v;
        return;
    }
    if (off < kOtgRegsWords * 4u) g_otg[off >> 2] = v;
}

// Прокси-регистры: дают драйверу обычный синтаксис lvalue, но позволяют
// двойнику эмулировать побочные эффекты железа (EPENA, FIFO, W1C и т.п.).
struct OtgReg32 {
    uint32_t off;
    operator uint32_t() const noexcept { return otg_read(off); }
    OtgReg32& operator=(uint32_t v) noexcept { otg_write(off, v); return *this; }
    OtgReg32& operator|=(uint32_t v) noexcept { otg_write(off, otg_read(off) | v); return *this; }
    OtgReg32& operator&=(uint32_t v) noexcept { otg_write(off, otg_read(off) & v); return *this; }
    OtgReg32& operator^=(uint32_t v) noexcept { otg_write(off, otg_read(off) ^ v); return *this; }
};

struct OtgFifo {
    uint32_t n;
    operator uint32_t() const noexcept { return otg_fifo_read(n); }
    OtgFifo& operator=(uint32_t v) noexcept { otg_fifo_write(n, v); return *this; }
};

// ---------------------------------------------------------------- G4 USB FS
constexpr uint16_t kUsbRegsWords = 0x200u;   // 0x400 байт
constexpr uint16_t kPmaWords = 0x200u;       // 1024 байта PMA
constexpr uint32_t kG4LogSize = 4096u;
constexpr uint16_t kG4Daddr = 0x4Cu;
constexpr uint16_t kG4Istr = 0x44u;

inline uint16_t g_usb[kUsbRegsWords];
inline uint16_t g_pma[kPmaWords];
inline bool g_g4_auto_tx[4] = {false, true, true, true};
inline uint8_t g_g4_tx_log[4][kG4LogSize];
inline uint32_t g_g4_tx_log_len[4];
inline uint32_t g_g4_tx_packets[4];
inline uint32_t g_g4_rx_packets[4];

inline uint16_t g4_reg(uint16_t off) noexcept { return g_usb[off >> 1]; }
inline uint16_t g4_pma16(uint16_t off) noexcept { return g_pma[off >> 1]; }
inline void g4_pma_set16(uint16_t off, uint16_t v) noexcept { g_pma[off >> 1] = v; }
inline uint8_t g4_reg8(uint16_t off) noexcept { return static_cast<uint8_t>(g_usb[off >> 1]); }

inline void g4_reset_fake() noexcept {
    std::memset(g_usb, 0, sizeof(g_usb));
    std::memset(g_pma, 0, sizeof(g_pma));
    for (uint32_t i = 0u; i < 4u; ++i) g_g4_auto_tx[i] = (i != 0u);
    std::memset(g_g4_tx_log, 0, sizeof(g_g4_tx_log));
    std::memset(g_g4_tx_log_len, 0, sizeof(g_g4_tx_log_len));
    std::memset(g_g4_tx_packets, 0, sizeof(g_g4_tx_packets));
    std::memset(g_g4_rx_packets, 0, sizeof(g_g4_rx_packets));
}

inline void g4_pma_write_bytes(uint16_t addr, const uint8_t* data, uint32_t len) noexcept {
    for (uint32_t i = 0u; i < len; ++i) {
        const uint32_t a = static_cast<uint32_t>(addr) + i;
        if ((a >> 1) >= kPmaWords) break;
        if ((a & 1u) == 0u) {
            g_pma[a >> 1] = static_cast<uint16_t>((g_pma[a >> 1] & 0xFF00u) | data[i]);
        } else {
            g_pma[a >> 1] = static_cast<uint16_t>((g_pma[a >> 1] & 0x00FFu) |
                                                 (static_cast<uint16_t>(data[i]) << 8));
        }
    }
}

inline void g4_pma_read_bytes(uint16_t addr, uint8_t* data, uint32_t len) noexcept {
    for (uint32_t i = 0u; i < len; ++i) {
        const uint32_t a = static_cast<uint32_t>(addr) + i;
        if ((a >> 1) >= kPmaWords) break;
        const uint16_t w = g_pma[a >> 1];
        data[i] = static_cast<uint8_t>((a & 1u) == 0u ? (w & 0xFFu) : (w >> 8));
    }
}

// Завершение IN-пакета: фиксируем данные из PMA (TX_ADDR/TX_COUNT из
// descriptor table), выставляем CTR_TX и переводим STAT_TX в NAK.
inline uint16_t g4_complete_tx_apply(uint8_t ep, uint16_t e) noexcept {
    const uint16_t desc = static_cast<uint16_t>(ep * 8u);
    const uint16_t addr = g_pma[desc >> 1];
    const uint16_t count = static_cast<uint16_t>(g_pma[(desc + 2u) >> 1] & 0x03FFu);
    uint32_t log = g_g4_tx_log_len[ep];
    uint32_t n = count;
    if (log + n > kG4LogSize) n = (log < kG4LogSize) ? (kG4LogSize - log) : 0u;
    if (n != 0u && log < kG4LogSize) {
        g4_pma_read_bytes(addr, g_g4_tx_log[ep] + log, n);
        g_g4_tx_log_len[ep] = log + n;
    }
    ++g_g4_tx_packets[ep];
    uint16_t out = static_cast<uint16_t>(e | 0x0080u);        // CTR_TX
    out = static_cast<uint16_t>((out & ~0x0030u) | 0x0020u);   // STAT_TX = NAK
    return out;
}

inline uint16_t usb_read(uint16_t off) noexcept {
    if (off < kUsbRegsWords * 2u) return g_usb[off >> 1];
    return 0u;
}

inline void usb_write(uint16_t off, uint16_t v) noexcept {
    if (off <= 0x0Cu && (off & 3u) == 0u) {
        const uint8_t ep = static_cast<uint8_t>(off >> 2);
        const uint16_t e = g_usb[off >> 1];
        constexpr uint16_t rw = 0x000Fu | 0x0600u | 0x0100u;      // EA/EP_TYPE/EP_KIND
        constexpr uint16_t tog = 0x0030u | 0x0040u | 0x3000u | 0x4000u;
        constexpr uint16_t rcw0 = 0x0800u | 0x8000u | 0x0080u;   // SETUP/CTR_RX/CTR_TX
        uint16_t n = static_cast<uint16_t>(
            (v & rw) | (e & v & rcw0) | (e & ~(rw | tog | rcw0)) | ((e ^ v) & tog));
        if (g_g4_auto_tx[ep] && ((n & 0x0030u) == 0x0030u)) {
            n = g4_complete_tx_apply(ep, n);
        }
        g_usb[off >> 1] = n;
        return;
    }
    if (off == kG4Istr) {
        g_usb[off >> 1] = static_cast<uint16_t>(g_usb[off >> 1] & v);  // rc_w0
        return;
    }
    if (off < kUsbRegsWords * 2u) g_usb[off >> 1] = v;
}

inline void g4_inject_irq(uint8_t ep) noexcept {
    g_usb[kG4Istr >> 1] =
        static_cast<uint16_t>((g_usb[kG4Istr >> 1] & ~0x000Fu) | ep | 0x8000u);
}

// Входящий пакет (OUT/SETUP): кладём данные в RX-буфер из descriptor table,
// обновляем COUNT_RX, выставляем CTR_RX (+SETUP для setup) и ISTR.
inline void g4_inject_packet(uint8_t ep, bool setup, const uint8_t* data,
                             uint32_t len) noexcept {
    const uint16_t desc = static_cast<uint16_t>(ep * 8u);
    const uint16_t rx_addr = g_pma[(desc + 4u) >> 1];
    if (data != nullptr && len != 0u) g4_pma_write_bytes(rx_addr, data, len);
    g_pma[(desc + 6u) >> 1] = static_cast<uint16_t>(len & 0x03FFu);
    const uint16_t e_off = static_cast<uint16_t>(ep * 4u);
    uint16_t e = g_usb[e_off >> 1];
    e = static_cast<uint16_t>(e | 0x8000u);                    // CTR_RX
    e = static_cast<uint16_t>((e & ~0x3000u) | 0x2000u);       // STAT_RX = NAK
    if (setup) {
        e = static_cast<uint16_t>(e | 0x0800u);                // SETUP
        e = static_cast<uint16_t>((e & ~0x0030u) | 0x0020u);   // STAT_TX = NAK
    }
    g_usb[e_off >> 1] = e;
    ++g_g4_rx_packets[ep];
    g4_inject_irq(ep);
}

inline void g4_inject_in_done(uint8_t ep) noexcept {
    const uint16_t e_off = static_cast<uint16_t>(ep * 4u);
    g_usb[e_off >> 1] = g4_complete_tx_apply(ep, g_usb[e_off >> 1]);
    g4_inject_irq(ep);
}

inline void g4_inject_reset() noexcept {
    for (uint32_t ep = 0u; ep < 4u; ++ep) g_usb[ep * 2u] = 0u;
    g_usb[kG4Daddr >> 1] = 0u;
    g_usb[kG4Istr >> 1] |= 0x0400u;   // RESET
}

struct UsbReg16 {
    uint16_t off;
    operator uint16_t() const noexcept { return usb_read(off); }
    UsbReg16& operator=(uint16_t v) noexcept { usb_write(off, v); return *this; }
    UsbReg16& operator|=(uint16_t v) noexcept { usb_write(off, static_cast<uint16_t>(usb_read(off) | v)); return *this; }
    UsbReg16& operator&=(uint16_t v) noexcept { usb_write(off, static_cast<uint16_t>(usb_read(off) & v)); return *this; }
    UsbReg16& operator^=(uint16_t v) noexcept { usb_write(off, static_cast<uint16_t>(usb_read(off) ^ v)); return *this; }
};

struct PmaReg16 {
    uint16_t off;
    operator uint16_t() const noexcept { return g_pma[off >> 1]; }
    PmaReg16& operator=(uint16_t v) noexcept { g_pma[off >> 1] = v; return *this; }
};

// ------------------------------------------------------- RCC/GPIOA (F4 и G4)
struct FakeRcc {
    volatile uint32_t AHB1ENR;
    volatile uint32_t AHB2ENR;
    volatile uint32_t APB1ENR1;
};
struct FakeGpio {
    volatile uint32_t MODER;
    volatile uint32_t OSPEEDR;
    volatile uint32_t AFR[2];
};
inline FakeRcc g_rcc;
inline FakeGpio g_gpioa;

} // namespace embed::usb::fake

#define RCC (&embed::usb::fake::g_rcc)
#define GPIOA (&embed::usb::fake::g_gpioa)
#define RCC_AHB1ENR_GPIOAEN (1u << 0)
#define MCFRAME_RCC_APB1ENR (embed::usb::fake::g_rcc.APB1ENR1)
