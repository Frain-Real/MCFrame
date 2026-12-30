// platforms/stm32g4/usb_fs_g4.cpp
#include "usb_fs_g4.hpp"

#if defined(MCFRAME_SOC_STM32G4)

#if defined(MCFRAME_USB_REGS_FAKE)
#include "os/usb/usb_regs_fake.hpp"
#define USB_REG(off) (embed::usb::fake::UsbReg16{off})
#define USB_PMA(off) (embed::usb::fake::PmaReg16{off})
#else
#include "stm32m4_min.h"
#define USB_REG(off) (*reinterpret_cast<volatile uint16_t*>((kUsbBase + (off))))
#define USB_PMA(off) (*reinterpret_cast<volatile uint16_t*>((kPmaBase + (off))))
#endif

namespace embed::stm32g4::usb {
namespace {

constexpr uint32_t kUsbBase = 0x40005C00u;
constexpr uint32_t kPmaBase = 0x40006000u;

constexpr uint16_t kEp0r = 0x00u;
constexpr uint16_t kEp1r = 0x04u;
constexpr uint16_t kEp2r = 0x08u;
constexpr uint16_t kEp3r = 0x0Cu;
constexpr uint16_t kCntr = 0x40u;
constexpr uint16_t kIstr = 0x44u;
constexpr uint16_t kDaddr = 0x4Cu;
constexpr uint16_t kBtable = 0x50u;
constexpr uint16_t kBcdr = 0x58u;

constexpr uint16_t kEpEaMask = 0x000Fu;
constexpr uint16_t kEpStatTx = 0x0030u;
constexpr uint16_t kEpDtoTx = 0x0040u;
constexpr uint16_t kEpCtrTx = 0x0080u;
constexpr uint16_t kEpKind = 0x0100u;
constexpr uint16_t kEpTypeMask = 0x0600u;
constexpr uint16_t kEpTypeControl = 0x0200u;
constexpr uint16_t kEpTypeBulk = 0x0000u;
constexpr uint16_t kEpSetup = 0x0800u;
constexpr uint16_t kEpStatRx = 0x3000u;
constexpr uint16_t kEpDtoRx = 0x4000u;
constexpr uint16_t kEpCtrRx = 0x8000u;
constexpr uint16_t kEpTxValid = 0x0030u;
constexpr uint16_t kEpTxNak = 0x0020u;
constexpr uint16_t kEpTxStall = 0x0010u;
constexpr uint16_t kEpRxValid = 0x3000u;
constexpr uint16_t kEpRxNak = 0x2000u;
constexpr uint16_t kEpRxStall = 0x1000u;
constexpr uint16_t kEpRcW0Mask = static_cast<uint16_t>(kEpSetup | kEpCtrRx | kEpCtrTx);
constexpr uint16_t kEpToggleMask =
    static_cast<uint16_t>(kEpStatTx | kEpDtoTx | kEpStatRx | kEpDtoRx);
constexpr uint16_t kCntrFres = 0x0001u;
constexpr uint16_t kCntrResetM = 0x0400u;
constexpr uint16_t kCntrCtrM = 0x8000u;
constexpr uint16_t kIstReset = 0x0400u;
constexpr uint16_t kIstCtr = 0x8000u;
constexpr uint16_t kIstEpMask = 0x000Fu;
constexpr uint16_t kBcdrDppu = 0x8000u;

// PMA layout: BTABLE=0, descriptors 0..7 (64 B), buffers from 0x40.
// На STM32G4 PMA — 1024 байта, поэтому 4 endpoint'а по 2x64 байта влезают.
constexpr uint16_t kEp0Rx = 0x0040u;
constexpr uint16_t kEp0Tx = 0x0080u;
constexpr uint16_t kEp1Rx = 0x00C0u;
constexpr uint16_t kEp1Tx = 0x0100u;
constexpr uint16_t kEp2Rx = 0x0140u;
constexpr uint16_t kEp2Tx = 0x0180u;
constexpr uint16_t kEp3Rx = 0x01C0u;
constexpr uint16_t kEp3Tx = 0x0200u;
constexpr uint8_t  kBulkEpCount = 3u;   // EP1..EP3 (EP0 — control)

void pma_write(uint16_t addr, const void* data, Size len) noexcept {
    const auto* p = static_cast<const uint8_t*>(data);
    for (Size i = 0u; i < len; i += 2u) {
        uint16_t v = p[i];
        if (i + 1u < len) v |= static_cast<uint16_t>(p[i + 1u]) << 8;
        USB_PMA(static_cast<uint16_t>(addr + i)) = v;
    }
}
void pma_read(uint16_t addr, void* data, Size len) noexcept {
    auto* p = static_cast<uint8_t*>(data);
    for (Size i = 0u; i < len; i += 2u) {
        const uint16_t v = USB_PMA(static_cast<uint16_t>(addr + i));
        p[i] = static_cast<uint8_t>(v);
        if (i + 1u < len) p[i + 1u] = static_cast<uint8_t>(v >> 8);
    }
}
void pma_write16(uint16_t addr, uint16_t v) noexcept { USB_PMA(addr) = v; }

void ep_rx_count(uint8_t ep, uint16_t count) noexcept {
    const uint16_t b = static_cast<uint16_t>(ep * 8u);
    if (ep == 0u) {
        pma_write16(static_cast<uint16_t>(b + 6u), count);
    } else if (count > 62u) {
        // BL_SIZE=1, NUM_BLOCK = count/32 (64 Б → 0x8800); раньше писалось
        // (1<<15)|(1<<10)|count, что задавало буфер всего 32 байта.
        pma_write16(static_cast<uint16_t>(b + 6u),
                    static_cast<uint16_t>((1u << 15) | ((count >> 5) << 10)));
    } else {
        pma_write16(static_cast<uint16_t>(b + 6u), count);
    }
}
void ep_tx_count(uint8_t ep, uint16_t count) noexcept {
    pma_write16(static_cast<uint16_t>(ep * 8u + 2u), count);
}
void ep_addr(uint8_t ep, uint16_t rx, uint16_t tx) noexcept {
    pma_write16(static_cast<uint16_t>(ep * 8u + 4u), rx);
    pma_write16(static_cast<uint16_t>(ep * 8u), tx);
}

uint16_t ep_reg(uint8_t ep) noexcept { return USB_REG(static_cast<uint16_t>(ep * 4u)); }

// Запись EPnR с учётом toggle-семантики STM32 USB FS:
//  * EA/EP_TYPE/EP_KIND — обычные rw-биты (пишем желаемое значение);
//  * STAT_TX/STAT_RX/DTOG_TX/DTOG_RX — toggle (пишем 1 там, где нужно
//    инвертировать текущее значение);
//  * CTR_TX/CTR_RX/SETUP — rc_w0 (1 сохраняет бит, 0 сбрасывает).
void ep_write_state(uint8_t ep, uint16_t ep_type, uint16_t stat_tx, uint16_t stat_rx,
                    uint16_t clear_bits, uint16_t toggle_extra = 0u) noexcept {
    const uint16_t e = ep_reg(ep);
    uint16_t w = static_cast<uint16_t>(e & kEpRcW0Mask);
    w = static_cast<uint16_t>(w & static_cast<uint16_t>(~clear_bits));
    w = static_cast<uint16_t>(w | (static_cast<uint16_t>(ep) & kEpEaMask) |
                              (ep_type & kEpTypeMask) | (e & kEpKind));
    w = static_cast<uint16_t>(w | static_cast<uint16_t>((e ^ stat_tx) & kEpStatTx));
    w = static_cast<uint16_t>(w | static_cast<uint16_t>((e ^ stat_rx) & kEpStatRx));
    w = static_cast<uint16_t>(w | (toggle_extra & kEpToggleMask));
    USB_REG(static_cast<uint16_t>(ep * 4u)) = w;
}

} // namespace

Status UsbFsG4Hal::init(SetupCallback on_setup, OutCallback on_out, void* ctx) noexcept {
    setup_cb_ = on_setup; out_cb_ = on_out; ctx_ = ctx;
    ctrl_out_len_ = ctrl_pos_ = 0u;
    ctrl_in_ = nullptr; ctrl_in_len_ = ctrl_in_pos_ = 0u; ctrl_in_active_ = false;
    pending_setup_ = embed::usb::Setup{};
    expect_out_ = false;
    pending_address_ = 0u; address_pending_ = false;
    for (uint8_t i = 0u; i < kBulkEpCount; ++i) {
        out_head_[i] = 0u;
        out_count_[i] = 0u;
    }

    // На STM32G4 GPIOA висит на AHB2 (RCC_AHB2ENR.GPIOAEN), а не на AHB1.
    RCC->AHB2ENR |= (1u << 0);                    // GPIOAEN
    MCFRAME_RCC_APB1ENR |= (1u << 26);            // USBEN (APB1ENR1, G4)
    GPIOA->MODER = (GPIOA->MODER & ~((3u << 22) | (3u << 24))) |
                   ((2u << 22) | (2u << 24));
    GPIOA->AFR[1] = (GPIOA->AFR[1] & ~((0xFu << 12) | (0xFu << 16))) |
                    ((10u << 12) | (10u << 16));

    USB_REG(kCntr) = kCntrFres;
    for (volatile uint32_t i = 0u; i < 10000u; ++i) { }
    USB_REG(kCntr) = 0u;
    USB_REG(kBtable) = 0u;
    ep_addr(0u, kEp0Rx, kEp0Tx);
    ep_addr(1u, kEp1Rx, kEp1Tx);
    ep_addr(2u, kEp2Rx, kEp2Tx);
    ep_addr(3u, kEp3Rx, kEp3Tx);
    for (uint8_t ep = 0u; ep <= kBulkEpCount; ++ep) ep_rx_count(ep, 64u);
    ep_write_state(0u, kEpTypeControl, kEpTxNak, kEpRxValid, 0u);
    for (uint8_t ep = 1u; ep <= kBulkEpCount; ++ep) {
        ep_write_state(ep, kEpTypeBulk, kEpTxNak, kEpRxValid, 0u);
    }
    USB_REG(kDaddr) = 0x80u;
    USB_REG(kBcdr) |= kBcdrDppu;
    USB_REG(kCntr) = static_cast<uint16_t>(kCntrCtrM | kCntrResetM);
    inited_ = true;
    return Status::Ok;
}

void UsbFsG4Hal::poll() noexcept {
    if (!inited_) return;
    const uint16_t istr = USB_REG(kIstr);
    if ((istr & kIstReset) != 0u) {
        USB_REG(kIstr) = static_cast<uint16_t>(~kIstReset);
        handle_reset();
    }
    if ((istr & kIstCtr) != 0u) {
        const uint8_t ep = static_cast<uint8_t>(istr & kIstEpMask);
        USB_REG(kIstr) = static_cast<uint16_t>(~kIstCtr);
        if (ep == 0u) handle_ep0();
        else if (ep <= kBulkEpCount) handle_ep(ep);
    }
}

void UsbFsG4Hal::handle_reset() noexcept {
    USB_REG(kDaddr) = 0x80u;
    ep_write_state(0u, kEpTypeControl, kEpTxNak, kEpRxValid, 0u);
    for (uint8_t ep = 1u; ep <= kBulkEpCount; ++ep) {
        ep_write_state(ep, kEpTypeBulk, kEpTxNak, kEpRxValid, 0u);
        out_head_[ep - 1u] = 0u;
        out_count_[ep - 1u] = 0u;
    }
    for (uint8_t ep = 0u; ep <= kBulkEpCount; ++ep) ep_rx_count(ep, 64u);
    ctrl_in_ = nullptr; ctrl_in_len_ = ctrl_in_pos_ = 0u; ctrl_in_active_ = false;
    ctrl_out_len_ = ctrl_pos_ = 0u; expect_out_ = false;
    pending_address_ = 0u; address_pending_ = false;
}

void UsbFsG4Hal::handle_ep0() noexcept {
    uint16_t e = ep_reg(0u);
    if ((e & kEpCtrRx) != 0u) {
        if ((e & kEpSetup) != 0u) {
            uint8_t b[8]{};
            pma_read(kEp0Rx, b, sizeof(b));
            embed::usb::Setup s{};
            s.type = b[0]; s.request = b[1];
            s.value = static_cast<uint16_t>(b[2] | (b[3] << 8));
            s.index = static_cast<uint16_t>(b[4] | (b[5] << 8));
            s.length = static_cast<uint16_t>(b[6] | (b[7] << 8));
            ctrl_out_len_ = 0u;
            ctrl_pos_ = 0u;
            pending_setup_ = s;
            expect_out_ = (s.length != 0u && !s.in());
            ep_write_state(0u, kEpTypeControl, kEpTxNak,
                           expect_out_ ? kEpRxValid : kEpRxNak,
                           static_cast<uint16_t>(kEpCtrRx | kEpSetup));
            if (!expect_out_) {
                if (setup_cb_ != nullptr) setup_cb_(ctx_, s, nullptr, 0u);
                else stall_ep0();
            }
        } else {
            const uint16_t cnt = USB_PMA(6u) & 0x3FFu;
            const Size room = sizeof(ctrl_out_) - ctrl_out_len_;
            const Size n = (cnt > room) ? room : cnt;
            pma_read(kEp0Rx, ctrl_out_ + ctrl_out_len_, n);
            ctrl_out_len_ += n;
            if (expect_out_ &&
                (ctrl_out_len_ >= pending_setup_.length || cnt < 64u)) {
                expect_out_ = false;
                ctrl_pos_ = 0u;
                ep_write_state(0u, kEpTypeControl, kEpTxNak, kEpRxNak,
                               static_cast<uint16_t>(kEpCtrRx));
                if (setup_cb_ != nullptr) {
                    setup_cb_(ctx_, pending_setup_, ctrl_out_, ctrl_out_len_);
                }
            } else if (expect_out_) {
                ep_write_state(0u, kEpTypeControl, kEpTxNak, kEpRxValid,
                               static_cast<uint16_t>(kEpCtrRx));
            } else {
                // Status OUT (ZLP) после IN data stage.
                ep_write_state(0u, kEpTypeControl, kEpTxNak, kEpRxNak,
                               static_cast<uint16_t>(kEpCtrRx));
            }
        }
    }
    e = ep_reg(0u);
    if ((e & kEpCtrTx) != 0u) {
        ep_write_state(0u, kEpTypeControl, kEpTxNak, kEpRxValid,
                       static_cast<uint16_t>(kEpCtrTx));
        if (ctrl_in_active_) {
            send_ep0_next();
        } else if (address_pending_) {
            USB_REG(kDaddr) = static_cast<uint16_t>(0x80u | pending_address_);
            address_pending_ = false;
        }
    }
}

void UsbFsG4Hal::handle_ep(uint8_t ep) noexcept {
    uint16_t e = ep_reg(ep);
    if ((e & kEpCtrRx) != 0u) {
        const uint16_t desc = static_cast<uint16_t>(ep * 8u);
        const uint16_t rx_addr = USB_PMA(static_cast<uint16_t>(desc + 4u));
        const uint16_t cnt = static_cast<uint16_t>(USB_PMA(static_cast<uint16_t>(desc + 6u)) & 0x3FFu);
        uint8_t tmp[64]{};
        const Size n = (cnt > sizeof(tmp)) ? sizeof(tmp) : cnt;
        pma_read(rx_addr, tmp, n);
        push_out(ep, tmp, n);
        if (out_cb_ != nullptr) out_cb_(ctx_, ep, tmp, n);
        ep_write_state(ep, kEpTypeBulk, kEpTxNak, kEpRxValid,
                       static_cast<uint16_t>(kEpCtrRx));
    }
    e = ep_reg(ep);
    if ((e & kEpCtrTx) != 0u) {
        ep_write_state(ep, kEpTypeBulk, kEpTxNak, kEpRxValid,
                       static_cast<uint16_t>(kEpCtrTx));
    }
}

void UsbFsG4Hal::push_out(uint8_t ep, const uint8_t* data, Size len) noexcept {
    if (ep == 0u || ep > kBulkEpCount) return;
    uint8_t* ring = out_buf_[ep - 1u];
    Size& head = out_head_[ep - 1u];
    Size& count = out_count_[ep - 1u];
    for (Size i = 0u; i < len; ++i) {
        if (count >= kOutRingSize) return;
        ring[(head + count) % kOutRingSize] = data[i];
        ++count;
    }
}

void UsbFsG4Hal::send_ep0_next() noexcept {
    if (!ctrl_in_active_) return;
    Size n = ctrl_in_len_ - ctrl_in_pos_;
    if (n > 64u) n = 64u;
    if (n != 0u) pma_write(kEp0Tx, ctrl_in_ + ctrl_in_pos_, n);
    ep_tx_count(0u, static_cast<uint16_t>(n));
    ep_write_state(0u, kEpTypeControl, kEpTxValid, kEpRxValid,
                   static_cast<uint16_t>(kEpCtrTx));
    ctrl_in_pos_ += n;
    if (ctrl_in_pos_ >= ctrl_in_len_) ctrl_in_active_ = false;
}

Status UsbFsG4Hal::ep0_write(const void* data, Size len) noexcept {
    if (!inited_) return Status::Unavailable;
    if (len != 0u && data == nullptr) return Status::InvalidArg;
    if (len > sizeof(ctrl_in_buf_)) return Status::NoMemory;
    const auto* src = static_cast<const uint8_t*>(data);
    for (Size i = 0u; i < len; ++i) ctrl_in_buf_[i] = src[i];
    ctrl_in_ = ctrl_in_buf_;
    ctrl_in_len_ = len; ctrl_in_pos_ = 0u; ctrl_in_active_ = true;
    send_ep0_next();
    return Status::Ok;
}

Status UsbFsG4Hal::ep0_read(void* data, Size cap, Size& got) noexcept {
    got = 0u;
    if (ctrl_pos_ >= ctrl_out_len_) return Status::Timeout;
    Size n = ctrl_out_len_ - ctrl_pos_;
    if (n > cap) n = cap;
    for (Size i = 0u; i < n; ++i) static_cast<uint8_t*>(data)[i] = ctrl_out_[ctrl_pos_ + i];
    ctrl_pos_ += n; got = n;
    return Status::Ok;
}

Status UsbFsG4Hal::ep_write(uint8_t ep, const void* data, Size len) noexcept {
    // Контракт Hal: ep — полный адрес endpoint (0x80 | номер для IN).
    const uint8_t num = static_cast<uint8_t>(ep & 0x0Fu);
    if (!inited_ || (ep & 0x80u) == 0u || (ep & 0x70u) != 0u ||
        num == 0u || num > kBulkEpCount) {
        return Status::InvalidArg;
    }
    if (len != 0u && data == nullptr) return Status::InvalidArg;
    const auto* p = static_cast<const uint8_t*>(data);
    const uint16_t tx_addr = USB_PMA(static_cast<uint16_t>(num * 8u));
    // Длинные передачи (MSC 512 Б, RNDIS ~1580 Б) режем на 64-байтные
    // пакеты; каждый пакет ждёт CTR_TX, иначе PMA/STAT перезапишутся.
    Size pos = 0u;
    do {
        Size chunk = len - pos;
        if (chunk > 64u) chunk = 64u;
        if (chunk != 0u) pma_write(tx_addr, p + pos, chunk);
        ep_tx_count(num, static_cast<uint16_t>(chunk));
        ep_write_state(num, kEpTypeBulk, kEpTxValid, kEpRxValid,
                       static_cast<uint16_t>(kEpCtrTx));
        uint32_t guard = 1000000u;
        while ((ep_reg(num) & kEpCtrTx) == 0u) {
            if (--guard == 0u) return Status::Timeout;
        }
        ep_write_state(num, kEpTypeBulk, kEpTxNak, kEpRxValid,
                       static_cast<uint16_t>(kEpCtrTx));
        pos += chunk;
        if (chunk == 0u) break;          // ZLP
    } while (pos < len);
    return Status::Ok;
}

Status UsbFsG4Hal::ep_read(uint8_t ep, void* data, Size cap, Size& got) noexcept {
    got = 0u;
    const uint8_t num = static_cast<uint8_t>(ep & 0x0Fu);
    if (!inited_ || (ep & 0x80u) != 0u || (ep & 0x70u) != 0u ||
        num == 0u || num > kBulkEpCount) {
        return Status::InvalidArg;
    }
    if (cap != 0u && data == nullptr) return Status::InvalidArg;
    const uint8_t* ring = out_buf_[num - 1u];
    Size& head = out_head_[num - 1u];
    Size& count = out_count_[num - 1u];
    if (count == 0u) return Status::Timeout;
    Size n = count;
    if (n > cap) n = cap;
    auto* out = static_cast<uint8_t*>(data);
    for (Size i = 0u; i < n; ++i) out[i] = ring[(head + i) % kOutRingSize];
    head = (head + n) % kOutRingSize;
    count -= n;
    got = n;
    return Status::Ok;
}

void UsbFsG4Hal::stall_ep0() noexcept {
    ep_write_state(0u, kEpTypeControl, kEpTxStall, kEpRxStall, 0u);
}

Status UsbFsG4Hal::set_halt(uint8_t ep, bool halt) noexcept {
    if (!inited_) return Status::Unavailable;
    const uint8_t num = static_cast<uint8_t>(ep & 0x0Fu);
    if ((ep & 0x70u) != 0u || num == 0u || num > kBulkEpCount) return Status::InvalidArg;
    if ((ep & 0x80u) != 0u) {
        ep_write_state(num, kEpTypeBulk, halt ? kEpTxStall : kEpTxNak, kEpRxValid, 0u);
    } else {
        ep_write_state(num, kEpTypeBulk, kEpTxNak, halt ? kEpRxStall : kEpRxValid, 0u);
    }
    return Status::Ok;
}

Status UsbFsG4Hal::suspend() noexcept {
    if (!inited_) return Status::Unavailable;
    USB_REG(kCntr) |= (1u << 3);           // FSUSP
    return Status::Ok;
}
Status UsbFsG4Hal::resume() noexcept {
    if (!inited_) return Status::Unavailable;
    USB_REG(kCntr) &= static_cast<uint16_t>(~(1u << 3));  // clear FSUSP
    USB_REG(kCntr) |= (1u << 4);           // RESUME
    USB_REG(kCntr) &= static_cast<uint16_t>(~(1u << 4));
    return Status::Ok;
}

Status UsbFsG4Hal::set_address(uint8_t address) noexcept {
    if (!inited_) return Status::Unavailable;
    pending_address_ = static_cast<uint8_t>(address & 0x7Fu);
    address_pending_ = true;
    return Status::Ok;
}

} // namespace embed::stm32g4::usb

#endif
