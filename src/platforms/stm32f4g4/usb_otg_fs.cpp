// platforms/stm32f4g4/usb_otg_fs.cpp
#include "usb_otg_fs.hpp"

#if defined(MCFRAME_SOC_STM32F4)

#if defined(MCFRAME_USB_REGS_FAKE)
#include "os/usb/usb_regs_fake.hpp"
#define OTG_REG(off) (embed::usb::fake::OtgReg32{(off)})
#define OTG_FIFO(n)  (embed::usb::fake::OtgFifo{n})
#else
#include "stm32m4_min.h"
#define OTG_REG(off) (*reinterpret_cast<volatile uint32_t*>((kOtgBase + (off))))
#define OTG_FIFO(n)  (*reinterpret_cast<volatile uint32_t*>((kOtgBase + 0x1000u + (n) * 0x1000u)))
#endif

namespace embed::stm32f4g4::usb {
namespace {

constexpr uint32_t kOtgBase = 0x50000000UL;

constexpr uint32_t kGahbcfg   = 0x008u;
constexpr uint32_t kGusbcfg   = 0x00Cu;
constexpr uint32_t kGrstctl   = 0x010u;
constexpr uint32_t kGintsts   = 0x014u;
constexpr uint32_t kGintmsk   = 0x018u;
constexpr uint32_t kGrxstsp   = 0x020u;
constexpr uint32_t kGrxfsiz   = 0x024u;
constexpr uint32_t kDieptxf0  = 0x028u;
constexpr uint32_t kDieptxf1  = 0x044u;
constexpr uint32_t kDieptxf2  = 0x048u;
constexpr uint32_t kDieptxf3  = 0x04Cu;
constexpr uint32_t kGccfg     = 0x038u;
constexpr uint32_t kDcfg      = 0x800u;
constexpr uint32_t kDctl      = 0x804u;
constexpr uint32_t kDiepmsk   = 0x810u;
constexpr uint32_t kDoepmsk   = 0x814u;
constexpr uint32_t kDaintmsk  = 0x81Cu;
constexpr uint32_t kEpStride  = 0x20u;
constexpr uint32_t kDiepctlBase  = 0x900u;
constexpr uint32_t kDiepintBase  = 0x908u;
constexpr uint32_t kDieptsizBase = 0x910u;
constexpr uint32_t kDoepctlBase  = 0xB00u;
constexpr uint32_t kDoepintBase  = 0xB08u;
constexpr uint32_t kDoeptsizBase = 0xB10u;
constexpr uint32_t diepctl(uint32_t ep) noexcept { return kDiepctlBase + ep * kEpStride; }
constexpr uint32_t diepint(uint32_t ep) noexcept { return kDiepintBase + ep * kEpStride; }
constexpr uint32_t dieptsiz(uint32_t ep) noexcept { return kDieptsizBase + ep * kEpStride; }
constexpr uint32_t doepctl(uint32_t ep) noexcept { return kDoepctlBase + ep * kEpStride; }
constexpr uint32_t doeptsiz(uint32_t ep) noexcept { return kDoeptsizBase + ep * kEpStride; }

constexpr uint32_t kGintRxFlvl = 1u << 4;
constexpr uint32_t kGintUsbRst = 1u << 12;
constexpr uint32_t kGintEnumDne = 1u << 13;
constexpr uint32_t kGintIepInt = 1u << 18;
constexpr uint32_t kGintOepInt = 1u << 19;
constexpr uint32_t kDctlSdis   = 1u << 1;
constexpr uint32_t kDiepEpena  = 1u << 31;
constexpr uint32_t kDiepCnak   = 1u << 26;
constexpr uint32_t kDiepStall  = 1u << 21;
constexpr uint32_t kDiepSnak   = 1u << 27;
constexpr uint32_t kUsbaep     = 1u << 15;
constexpr uint32_t kEptypeCtl  = 0u << 18;
constexpr uint32_t kEptypeBulk = 2u << 18;
constexpr uint32_t kMpsiz64    = 64u;
constexpr uint32_t kEp0Packet  = 64u;
constexpr uint8_t  kBulkEpCount = 3u;   // EP1..EP3 (EP0 — control)
constexpr uint32_t kDiepintXfrc = 1u << 0;
// DCFG: DSPD[1:0], DAD[10:4]. Адрес устройства — только поле DAD; маска 0x7F
// задевала DSPD и не попадала в DAD.
constexpr uint32_t kDcfgDspdMask = 0x3u;
constexpr uint32_t kDcfgDadShift = 4u;
constexpr uint32_t kDcfgDadMask = 0x7Fu << kDcfgDadShift;

bool wait_ahb_idle() noexcept {
    uint32_t guard = 100000u;
    while ((OTG_REG(kGrstctl) & (1u << 31)) == 0u) {
        if (--guard == 0u) return false;
    }
    return true;
}

void fifo_flush(uint32_t fifo) noexcept {
    OTG_REG(kGrstctl) |= (1u << 5) | ((fifo & 0x1Fu) << 6);
    uint32_t guard = 100000u;
    while ((OTG_REG(kGrstctl) & (1u << 5)) != 0u && --guard != 0u) { }
}

void write_fifo(uint32_t ep, const uint8_t* data, Size len) noexcept {
    const Size words = (len + 3u) / 4u;
    for (Size i = 0u; i < words; ++i) {
        uint32_t v = 0u;
        for (Size b = 0u; b < 4u; ++b) {
            const Size idx = i * 4u + b;
            if (idx < len) v |= static_cast<uint32_t>(data[idx]) << (8u * b);
        }
        OTG_FIFO(ep) = v;
    }
}

// Приёмный FIFO у OTG FS общий для всех OUT endpoint и читается только
// через FIFO0; TX FIFO у каждого IN endpoint свой (FIFO(ep)).
Size read_fifo(uint8_t* data, Size len) noexcept {
    const Size words = (len + 3u) / 4u;
    Size done = 0u;
    for (Size i = 0u; i < words; ++i) {
        const uint32_t v = OTG_FIFO(0u);
        for (Size b = 0u; b < 4u && done < len; ++b) {
            data[done++] = static_cast<uint8_t>(v >> (8u * b));
        }
    }
    return done;
}

// EP0 — control, EP1..3 — bulk 64 байта; USBAEP обязателен, иначе ядро
// игнорирует endpoint (раньше ставился только MPSIZ|EP_TYPE).
void configure_ep(uint32_t ep, uint32_t type) noexcept {
    OTG_REG(diepctl(ep)) = kUsbaep | kMpsiz64 | type;
    OTG_REG(doepctl(ep)) = kUsbaep | kMpsiz64 | type;
}

void arm_out_ep(uint8_t ep) noexcept {
    OTG_REG(doeptsiz(ep)) = kMpsiz64 | (1u << 19);
    OTG_REG(doepctl(ep)) = (OTG_REG(doepctl(ep)) & ~kDiepStall) | kDiepEpena | kDiepCnak;
}

bool wait_tx_done(uint32_t ep) noexcept {
    uint32_t guard = 1000000u;
    while ((OTG_REG(diepint(ep)) & kDiepintXfrc) == 0u) {
        if (--guard == 0u) return false;
    }
    OTG_REG(diepint(ep)) = kDiepintXfrc;
    return true;
}

} // namespace

Status OtgFsHal::init(SetupCallback on_setup, OutCallback on_out, void* ctx) noexcept {
    setup_cb_ = on_setup;
    out_cb_ = on_out;
    ctx_ = ctx;
    ctrl_out_len_ = 0u;
    ctrl_pos_ = 0u;
    ctrl_in_data_ = nullptr;
    ctrl_in_len_ = 0u;
    ctrl_in_pos_ = 0u;
    ctrl_in_active_ = false;
    expect_out_ = false;
    pending_address_ = 0u;
    address_pending_ = false;
    for (uint8_t i = 0u; i < kBulkEpCount; ++i) {
        out_head_[i] = 0u;
        out_count_[i] = 0u;
    }

    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN;
    RCC->AHB2ENR |= (1u << 7);       // OTGFSEN (F4, AHB2)

    // PA11/PA12 — AF10 (OTG FS DM/DP).
    GPIOA->MODER = (GPIOA->MODER & ~((3u << 22) | (3u << 24))) |
                   ((2u << 22) | (2u << 24));
    GPIOA->OSPEEDR |= (3u << 22) | (3u << 24);
    GPIOA->AFR[1] = (GPIOA->AFR[1] & ~((0xFu << 12) | (0xFu << 16))) |
                    ((10u << 12) | (10u << 16));

    OTG_REG(kGrstctl) |= 1u;
    if (!wait_ahb_idle()) return Status::HardwareError;

    OTG_REG(kGusbcfg) |= (1u << 30);          // FDMOD: device mode
    OTG_REG(kGusbcfg) = (OTG_REG(kGusbcfg) & ~(0xFu << 10)) | (9u << 10);
    OTG_REG(kGccfg) &= ~(1u << 16);           // PWRDWN = 0
    OTG_REG(kGahbcfg) |= 1u;                  // GINTMSK
    OTG_REG(kDcfg) = (OTG_REG(kDcfg) & ~kDcfgDspdMask) | 3u;   // full speed
    OTG_REG(kDctl) |= kDctlSdis;              // soft disconnect
    configure_ep(0u, kEptypeCtl);
    for (uint8_t ep = 1u; ep <= kBulkEpCount; ++ep) configure_ep(ep, kEptypeBulk);
    // FIFO (в 32-битных словах, всего 320): RX 128, TX0 64, TX1..3 по 32.
    // Без этого TX FIFO не настроен и запись в FIFO EP1..3 не работает.
    OTG_REG(kGrxfsiz) = 128u;
    OTG_REG(kDieptxf0) = (64u << 16) | 128u;
    OTG_REG(kDieptxf1) = (32u << 16) | 192u;
    OTG_REG(kDieptxf2) = (32u << 16) | 224u;
    OTG_REG(kDieptxf3) = (32u << 16) | 256u;
    OTG_REG(kDaintmsk) = 0xFFFFFFFFu;
    OTG_REG(kDiepmsk) = 0xFFFFFFFFu;
    OTG_REG(kDoepmsk) = 0xFFFFFFFFu;
    OTG_REG(kGintmsk) = kGintRxFlvl | kGintUsbRst | kGintEnumDne |
                        kGintIepInt | kGintOepInt;
    fifo_flush(0u);
    for (uint8_t ep = 1u; ep <= kBulkEpCount; ++ep) arm_out_ep(ep);

    OTG_REG(kDctl) &= ~kDctlSdis;             // подключиться к шине
    inited_ = true;
    return Status::Ok;
}

void OtgFsHal::poll() noexcept {
    if (!inited_) return;
    uint32_t st = OTG_REG(kGintsts);
    if ((st & kGintUsbRst) != 0u) {
        OTG_REG(kGintsts) = kGintUsbRst;
        handle_reset();
    }
    if ((st & kGintEnumDne) != 0u) {
        OTG_REG(kGintsts) = kGintEnumDne;
    }
    if ((st & kGintRxFlvl) != 0u) handle_rx();
    if ((st & kGintIepInt) != 0u) {
        if ((OTG_REG(diepint(0u)) & kDiepintXfrc) != 0u) handle_ep0_in_done();
        OTG_REG(kGintsts) = kGintIepInt;
    }
    if ((st & kGintOepInt) != 0u) OTG_REG(kGintsts) = kGintOepInt;
}

void OtgFsHal::handle_reset() noexcept {
    OTG_REG(kDcfg) &= ~kDcfgDadMask;          // address 0, DSPD не трогаем
    configure_ep(0u, kEptypeCtl);
    for (uint8_t ep = 1u; ep <= kBulkEpCount; ++ep) {
        configure_ep(ep, kEptypeBulk);
        arm_out_ep(ep);
        out_head_[ep - 1u] = 0u;
        out_count_[ep - 1u] = 0u;
    }
    ctrl_in_data_ = nullptr;
    ctrl_in_len_ = 0u;
    ctrl_in_pos_ = 0u;
    ctrl_in_active_ = false;
    ctrl_out_len_ = 0u;
    ctrl_pos_ = 0u;
    expect_out_ = false;
    ep0_out_last_len_ = 0u;
    pending_address_ = 0u;
    address_pending_ = false;
    pending_setup_ = embed::usb::Setup{};
    fifo_flush(0u);
}

void OtgFsHal::handle_rx() noexcept {
    const uint32_t pkt = OTG_REG(kGrxstsp);
    const uint8_t ep = static_cast<uint8_t>(pkt & 0x0Fu);
    const Size len = (pkt >> 4) & 0x7FFu;
    const uint8_t pktsts = static_cast<uint8_t>((pkt >> 17) & 0x0Fu);

    if (ep == 0u && pktsts == 6u && len >= 8u) {   // SETUP
        embed::usb::Setup s{};
        uint8_t b[8]{};
        (void)read_fifo(b, sizeof(b));
        s.type = b[0];
        s.request = b[1];
        s.value = static_cast<uint16_t>(b[2] | (b[3] << 8));
        s.index = static_cast<uint16_t>(b[4] | (b[5] << 8));
        s.length = static_cast<uint16_t>(b[6] | (b[7] << 8));

        pending_setup_ = s;
        ctrl_out_len_ = 0u;
        ctrl_pos_ = 0u;
        expect_out_ = false;
        ctrl_in_data_ = nullptr;
        ctrl_in_len_ = 0u;
        ctrl_in_pos_ = 0u;
        ctrl_in_active_ = false;
        // Новый SETUP снимает STALL с EP0 (ядро тоже сбрасывает его, но
        // не полагаемся на это для повторной попытки).
        OTG_REG(diepctl(0u)) &= ~kDiepStall;
        OTG_REG(doepctl(0u)) &= ~kDiepStall;

        if (s.length != 0u && !s.in()) {
            if (s.length > sizeof(ctrl_out_)) {
                stall_ep0();
                return;
            }
            expect_out_ = true;
            ctrl_out_len_ = 0u;
            ep0_out_last_len_ = 0u;
            // Принимаем data stage по одному 64-байтному пакету: OTG FS
            // должен получить EPENA, иначе OUT-данные (SET_LINE_CODING,
            // DFU DNLOAD, RNDIS SEND_ENCAPSULATED_COMMAND) не придут вовсе.
            arm_ep0_out();
            return;
        }

        if (setup_cb_ != nullptr) setup_cb_(ctx_, s, nullptr, 0u);
        else stall_ep0();
        return;
    }

    if (ep == 0u && (pktsts == 2u || pktsts == 3u)) {
        if (pktsts == 2u && expect_out_) {
            const Size room = sizeof(ctrl_out_) - ctrl_out_len_;
            const Size n = (len > room) ? room : len;
            ctrl_out_len_ += read_fifo(ctrl_out_ + ctrl_out_len_, n);
            ep0_out_last_len_ = len;
        } else if (pktsts == 2u) {
            // Status OUT (ZLP) после IN data stage или лишний пакет — поглотить.
            uint8_t tmp[8]{};
            (void)read_fifo(tmp, len < sizeof(tmp) ? len : sizeof(tmp));
        }
        if (pktsts == 3u && expect_out_) {
            if (ctrl_out_len_ >= pending_setup_.length ||
                ep0_out_last_len_ < kEp0Packet) {
                expect_out_ = false;
                ctrl_pos_ = 0u;
                if (setup_cb_ != nullptr) {
                    setup_cb_(ctx_, pending_setup_, ctrl_out_, ctrl_out_len_);
                } else {
                    stall_ep0();
                }
            } else {
                arm_ep0_out();      // data stage длиннее 64 Б — следующий пакет
            }
        }
        return;
    }

    if (ep != 0u && pktsts == 2u) {
        uint8_t tmp[64]{};
        const Size n = (len > sizeof(tmp)) ? sizeof(tmp) : len;
        const Size got = read_fifo(tmp, n);
        push_out(ep, tmp, got);
        if (out_cb_ != nullptr) out_cb_(ctx_, ep, tmp, got);
    }
}

void OtgFsHal::arm_ep0_out() noexcept {
    const Size remaining = pending_setup_.length - ctrl_out_len_;
    const Size pkt = (remaining > kEp0Packet) ? kEp0Packet : remaining;
    OTG_REG(doeptsiz(0u)) = static_cast<uint32_t>(pkt) | (1u << 19);
    OTG_REG(doepctl(0u)) = (OTG_REG(doepctl(0u)) & ~kDiepStall) | kDiepEpena | kDiepCnak;
}

void OtgFsHal::push_out(uint8_t ep, const uint8_t* data, Size len) noexcept {
    if (ep == 0u || ep > kBulkEpCount) return;
    uint8_t* ring = out_buf_[ep - 1u];
    Size& head = out_head_[ep - 1u];
    Size& count = out_count_[ep - 1u];
    for (Size i = 0u; i < len; ++i) {
        if (count >= kOutRingSize) return;   // переполнение — пакет отбрасывается
        ring[(head + count) % kOutRingSize] = data[i];
        ++count;
    }
}

void OtgFsHal::send_ep0_next() noexcept {
    if (!ctrl_in_active_) return;
    if (ctrl_in_pos_ >= ctrl_in_len_) {
        // ZLP/status IN: одна пустая передача.
        OTG_REG(dieptsiz(0u)) = 1u << 19;
        OTG_REG(diepctl(0u)) |= kDiepEpena | kDiepCnak;
        ctrl_in_active_ = false;
        return;
    }
    Size chunk = ctrl_in_len_ - ctrl_in_pos_;
    if (chunk > kEp0Packet) chunk = kEp0Packet;
    write_fifo(0u, ctrl_in_data_ + ctrl_in_pos_, chunk);
    OTG_REG(dieptsiz(0u)) = chunk | (1u << 19);
    OTG_REG(diepctl(0u)) |= kDiepEpena | kDiepCnak;
    ctrl_in_pos_ += chunk;
    if (ctrl_in_pos_ >= ctrl_in_len_) ctrl_in_active_ = false;
}

void OtgFsHal::handle_ep0_in_done() noexcept {
    OTG_REG(diepint(0u)) = kDiepintXfrc;
    if (ctrl_in_active_) {
        send_ep0_next();
        return;
    }
    // SET_ADDRESS применяется после завершения status stage, иначе хост
    // отправит status на старый адрес и enumeration сорвётся.
    if (address_pending_ && !ctrl_in_active_) {
        OTG_REG(kDcfg) = (OTG_REG(kDcfg) & ~kDcfgDadMask) |
                         (static_cast<uint32_t>(pending_address_ & 0x7Fu) << kDcfgDadShift);
        address_pending_ = false;
    }
}

Status OtgFsHal::ep0_write(const void* data, Size len) noexcept {
    if (!inited_) return Status::Unavailable;
    if (len != 0u && data == nullptr) return Status::InvalidArg;
    if (len > sizeof(ctrl_in_buf_)) return Status::NoMemory;
    const auto* src = static_cast<const uint8_t*>(data);
    for (Size i = 0u; i < len; ++i) ctrl_in_buf_[i] = src[i];
    ctrl_in_data_ = ctrl_in_buf_;
    ctrl_in_len_ = len;
    ctrl_in_pos_ = 0u;
    ctrl_in_active_ = true;
    send_ep0_next();
    return Status::Ok;
}

Status OtgFsHal::ep0_read(void* data, Size cap, Size& got) noexcept {
    got = 0u;
    if (ctrl_pos_ >= ctrl_out_len_) return Status::Timeout;
    Size n = ctrl_out_len_ - ctrl_pos_;
    if (n > cap) n = cap;
    auto* out = static_cast<uint8_t*>(data);
    for (Size i = 0u; i < n; ++i) out[i] = ctrl_out_[ctrl_pos_ + i];
    ctrl_pos_ += n;
    got = n;
    return Status::Ok;
}

Status OtgFsHal::ep_write(uint8_t ep, const void* data, Size len) noexcept {
    // Контракт Hal: ep — полный адрес endpoint (0x80 | номер для IN).
    const uint8_t num = static_cast<uint8_t>(ep & 0x0Fu);
    if (!inited_ || (ep & 0x80u) == 0u || (ep & 0x70u) != 0u ||
        num == 0u || num > kBulkEpCount) {
        return Status::InvalidArg;
    }
    if (len != 0u && data == nullptr) return Status::InvalidArg;
    const auto* p = static_cast<const uint8_t*>(data);
    // OTG FS: один transfer = один 64-байтный пакет (XFRSIZ EP0 ограничен
    // 7 битами), поэтому длинные передачи (MSC 512 Б, RNDIS ~1580 Б)
    // режем здесь и ждём XFRC после каждого пакета.
    Size pos = 0u;
    do {
        Size chunk = len - pos;
        if (chunk > kMpsiz64) chunk = kMpsiz64;
        if (chunk != 0u) write_fifo(num, p + pos, chunk);
        OTG_REG(dieptsiz(num)) = static_cast<uint32_t>(chunk) | (1u << 19);
        uint32_t ctl = OTG_REG(diepctl(num));
        ctl &= ~kDiepStall;
        ctl |= kDiepEpena | kDiepCnak;
        OTG_REG(diepctl(num)) = ctl;
        if (!wait_tx_done(num)) return Status::Timeout;
        pos += chunk;
        if (chunk == 0u) break;          // ZLP
    } while (pos < len);
    return Status::Ok;
}

Status OtgFsHal::ep_read(uint8_t ep, void* data, Size cap, Size& got) noexcept {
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
    for (Size i = 0u; i < n; ++i) {
        out[i] = ring[(head + i) % kOutRingSize];
    }
    head = (head + n) % kOutRingSize;
    count -= n;
    got = n;
    return Status::Ok;
}

void OtgFsHal::stall_ep0() noexcept {
    OTG_REG(diepctl(0u)) |= kDiepStall | kDiepSnak;
    OTG_REG(doepctl(0u)) |= (1u << 21);
}

Status OtgFsHal::set_halt(uint8_t ep, bool halt) noexcept {
    if (!inited_) return Status::Unavailable;
    const uint8_t num = static_cast<uint8_t>(ep & 0x0Fu);
    if ((ep & 0x70u) != 0u || num == 0u || num > kBulkEpCount) return Status::InvalidArg;
    if ((ep & 0x80u) != 0u) {
        uint32_t ctl = OTG_REG(diepctl(num));
        if (halt) {
            ctl |= kDiepStall;
        } else {
            ctl &= ~kDiepStall;
            ctl |= kDiepCnak;
        }
        OTG_REG(diepctl(num)) = ctl;
        return Status::Ok;
    }
    uint32_t ctl = OTG_REG(doepctl(num));
    if (halt) {
        ctl |= kDiepStall;
        OTG_REG(doepctl(num)) = ctl;
    } else {
        ctl &= ~kDiepStall;
        OTG_REG(doeptsiz(num)) = kMpsiz64 | (1u << 19);
        OTG_REG(doepctl(num)) = ctl | kDiepEpena | kDiepCnak;
    }
    return Status::Ok;
}

Status OtgFsHal::suspend() noexcept {
    // OTG FS уходит в suspend автоматически при отсутствии SOF.
    return inited_ ? Status::Ok : Status::Unavailable;
}
Status OtgFsHal::resume() noexcept {
    if (!inited_) return Status::Unavailable;
    OTG_REG(kDctl) |= 1u;                  // RWUSIG: resume signalling
    for (volatile uint32_t i = 0u; i < 80000u; ++i) { }
    OTG_REG(kDctl) &= ~1u;
    return Status::Ok;
}

Status OtgFsHal::set_address(uint8_t address) noexcept {
    if (!inited_) return Status::Unavailable;
    pending_address_ = address & 0x7Fu;
    address_pending_ = true;
    return Status::Ok;
}

} // namespace embed::stm32f4g4::usb

#endif // MCFRAME_SOC_STM32F4
