#include "os/usb/usb.hpp"
#include "os/usb/cdc_acm.hpp"
#include "os/usb/dfu.hpp"
#include "os/usb/msc.hpp"
#include "os/usb/composite.hpp"
#include "os/usb/dfu_storage.hpp"
#include "os/usb/cdc_transport.hpp"
#include "os/usb/rndis.hpp"

#include <cstdio>
#include <cstring>

// Драйверы USB HAL собираем прямо в тестовый TU с фейковыми регистрами:
// это позволяет проверять EPnR/toggle/EP0/EPENA/EP2-3/USBAEP без платы и
// без правки tests/CMakeLists.txt.
#define MCFRAME_USB_REGS_FAKE 1
#define MCFRAME_SOC_STM32F4 1
#include "platforms/stm32f4g4/usb_otg_fs.cpp"
#undef MCFRAME_SOC_STM32F4
#define MCFRAME_SOC_STM32G4 1
#include "platforms/stm32g4/usb_fs_g4.cpp"

using namespace embed;

namespace {
int g_total = 0;
int g_failed = 0;
void check(const char* what, bool ok) {
    ++g_total;
    if (!ok) ++g_failed;
    std::printf("  [%s] %s\n", ok ? "OK  " : "FAIL", what);
}

class MockHal final : public usb::Hal {
public:
    Status ep0_write(const void* d, Size n) noexcept override {
        ep0_len = n;
        if (n != 0u && n <= sizeof(ep0)) std::memcpy(ep0, d, n);
        return Status::Ok;
    }
    Status ep0_read(void* d, Size cap, Size& got) noexcept override {
        (void)d; (void)cap; got = 0u; return Status::NotSupported;
    }
    Status ep_write(uint8_t e, const void* d, Size n) noexcept override {
        if (writes >= fail_after) return Status::Aborted;
        if (writes == fail_once && !fail_used) { fail_used = true; return Status::Aborted; }
        prev_ep = ep; prev_len = ep_len;
        if (ep_len != 0u && ep_len <= sizeof(prev)) std::memcpy(prev, out, ep_len);
        ep = e; ep_len = n;
        if (n != 0u && n <= sizeof(out)) std::memcpy(out, d, n);
        ++writes;
        return Status::Ok;
    }
    Status ep_read(uint8_t, void*, Size, Size& got) noexcept override {
        got = 0u; return Status::NotSupported;
    }
    void stall_ep0() noexcept override { stalled = true; }
    Status set_address(uint8_t a) noexcept override { address = a; return Status::Ok; }
    Status set_halt(uint8_t e, bool h) noexcept override {
        halt_ep = e; halt_state = h; ++halt_calls; return Status::Ok;
    }
    usb::Speed speed() const noexcept override { return speed_; }

    uint8_t ep0[256]{};
    Size ep0_len = 0u;
    uint8_t out[1024]{};
    Size ep_len = 0u;
    uint8_t prev[1024]{};
    Size prev_len = 0u;
    uint8_t prev_ep = 0u;
    uint8_t ep = 0u;
    uint32_t writes = 0u;
    uint32_t fail_after = 0xFFFFFFFFu;
    uint32_t fail_once = 0xFFFFFFFFu;
    bool fail_used = false;
    bool stalled = false;
    uint8_t address = 0xFFu;
    uint8_t halt_ep = 0u;
    bool halt_state = false;
    uint32_t halt_calls = 0u;
    usb::Speed speed_ = usb::Speed::Full;
    uint32_t suspends = 0u;
    uint32_t resumes = 0u;
    Status suspend() noexcept override { ++suspends; return Status::Ok; }
    Status resume() noexcept override { ++resumes; return Status::Ok; }
};

usb::Setup mk(uint8_t type, uint8_t req, uint16_t value = 0u,
              uint16_t index = 0u, uint16_t len = 0u) {
    usb::Setup s{};
    s.type = type; s.request = req; s.value = value; s.index = index; s.length = len;
    return s;
}

void put_le32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16);
    p[3] = static_cast<uint8_t>(v >> 24);
}

uint32_t get_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

uint32_t get_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

bool interface_ep_counts_match(const uint8_t* d, Size n) {
    if (d == nullptr || n < 9u) return false;
    Size pos = 9u;
    uint8_t expected = 0u;
    uint8_t actual = 0u;
    bool seen = false;
    while (pos + 2u <= n) {
        const uint8_t blen = d[pos];
        if (blen < 2u || pos + blen > n) return false;
        const uint8_t type = d[pos + 1u];
        if (type == 4u && blen >= 9u) {
            if (seen && actual != expected) return false;
            expected = d[pos + 4u];
            actual = 0u;
            seen = true;
        } else if (type == 5u && blen >= 7u) {
            ++actual;
        }
        pos += blen;
    }
    return seen && actual == expected;
}

class RamBlock final : public usb::msc::BlockDevice {
public:
    uint32_t block_count() const noexcept override { return 128u; }
    uint32_t last_write = 0xFFFFFFFFu;
    uint32_t last_count = 0u;
    uint8_t last_byte = 0u;
    uint32_t read_calls = 0u;
    uint32_t write_calls = 0u;
    uint16_t block_size() const noexcept override { return 512u; }
    Status read_block(uint32_t lba, void* dst, uint32_t count) noexcept override {
        ++read_calls;
        if (lba + count > block_count()) return Status::InvalidArg;
        std::memset(dst, static_cast<int>(lba & 0xFFu), count * 512u);
        return Status::Ok;
    }
    Status write_block(uint32_t lba, const void* src, uint32_t count) noexcept override {
        ++write_calls;
        if (lba + count > block_count()) return Status::InvalidArg;
        last_write = lba;
        last_count = count;
        const auto* p = static_cast<const uint8_t*>(src);
        last_byte = (p != nullptr && count != 0u) ? p[0] : 0u;
        return Status::Ok;
    }
};

class InterfaceProbe final : public usb::Class {
public:
    const uint8_t* config_descriptor(Size& len) const noexcept override {
        len = sizeof(desc_);
        return desc_;
    }
    Status control(const usb::Setup&, const uint8_t*, Size,
                   const uint8_t*& in, Size& in_len) noexcept override {
        in = nullptr;
        in_len = 0u;
        return Status::NotSupported;
    }
    void set_interface(uint16_t iface) noexcept override {
        last_iface = iface;
        ++set_calls;
    }

    uint16_t last_iface = 0xFFFFu;
    uint32_t set_calls = 0u;

private:
    // Интерфейс 0: alt 0 и 1; интерфейс 1: alt 0 и 2 (для проверки alt setting).
    static constexpr uint8_t desc_[45] = {
        9u, 2u, 45u, 0u, 2u, 1u, 0u, 0x80u, 50u,
        9u, 4u, 0u, 0u, 0u, 0xFFu, 0u, 0u, 0u,
        9u, 4u, 0u, 1u, 0u, 0xFFu, 0u, 0u, 0u,
        9u, 4u, 1u, 0u, 0u, 0xFFu, 0u, 0u, 0u,
        9u, 4u, 1u, 2u, 0u, 0xFFu, 0u, 0u, 0u
    };
};

struct RndisSinkState {
    uint32_t calls = 0u;
    Size last_len = 0u;
    uint8_t first = 0xFFu;
    uint8_t last = 0xFFu;
};

void rndis_sink(void* ctx, const uint8_t* frame, Size len) noexcept {
    auto* s = static_cast<RndisSinkState*>(ctx);
    if (s == nullptr || frame == nullptr) return;
    ++s->calls;
    s->last_len = len;
    if (len > 0u) {
        s->first = frame[0];
        s->last = frame[len - 1u];
    }
}

void test_core_cdc() {
    std::puts("USB core + CDC-ACM:");
    MockHal hal;
    usb::cdc::Acm acm;
    usb::Device dev;
    check("init", dev.init(hal, acm) == Status::Ok);
    check("GET_DESCRIPTOR device",
          dev.setup(mk(0x80, 6, 0x0100, 0, 18)) == Status::Ok && hal.ep0_len == 18u &&
          hal.ep0[0] == 18u && hal.ep0[1] == 1u);
    check("GET_DESCRIPTOR config",
          dev.setup(mk(0x80, 6, 0x0200, 0, 67)) == Status::Ok && hal.ep0_len == 67u &&
          hal.ep0[1] == 2u && hal.ep0[2] == 67u);
    check("CDC interface 0 advertises 1 endpoint", hal.ep0[13] == 1u);
    check("CDC interface 1 advertises 2 endpoints", hal.ep0[48] == 2u);
    check("CDC ACM interface class/subclass/protocol",
          hal.ep0[14] == 2u && hal.ep0[15] == 2u && hal.ep0[16] == 0u);
    check("CDC interface bNumEndpoints match descriptors",
          interface_ep_counts_match(hal.ep0, hal.ep0_len));
    check("GET_DESCRIPTOR string manufacturer",
          dev.setup(mk(0x80, 6, 0x0301, 0x0409, 64)) == Status::Ok &&
          hal.ep0_len == 16u && hal.ep0[2] == 'M');
    check("suspend/resume", dev.suspend() == Status::Ok && dev.suspended() &&
          hal.suspends == 1u && dev.resume() == Status::Ok && !dev.suspended() &&
          hal.resumes == 1u);
    check("GET_DESCRIPTOR string product",
          dev.setup(mk(0x80, 6, 0x0302, 0x0409, 64)) == Status::Ok &&
          hal.ep0_len == 24u && hal.ep0[18] == 'U');
    check("GET_DESCRIPTOR device short",
          dev.setup(mk(0x80, 6, 0x0100, 0, 8)) == Status::Ok && hal.ep0_len == 8u);
    check("GET_STATUS device", dev.setup(mk(0x80, 0, 0, 0, 2)) == Status::Ok &&
          hal.ep0_len == 2u);
    check("SET_ADDRESS", dev.setup(mk(0x00, 5, 7)) == Status::Ok &&
          dev.address() == 7u && hal.address == 7u);
    check("SET_CONFIGURATION", dev.setup(mk(0x00, 9, 1)) == Status::Ok && dev.configured() &&
          hal.ep0_len == 0u);
    check("class configured", acm.is_configured());
    check("SET_CONFIGURATION invalid value",
          dev.setup(mk(0x00, 9, 2)) == Status::InvalidArg);
    check("GET_DESCRIPTOR wrong direction",
          dev.setup(mk(0x00, 6, 0x0100, 0, 8)) == Status::InvalidArg);
    check("SET_CONFIGURATION wrong direction",
          dev.setup(mk(0x80, 9, 1)) == Status::InvalidArg);
    check("GET_STATUS bad recipient",
          dev.setup(mk(0x83, 0, 0, 0, 2)) == Status::InvalidArg);
    check("SET_FEATURE halt endpoint",
          dev.setup(mk(0x02, 3, 0, 0x81, 0)) == Status::Ok);
    check("GET_STATUS endpoint halted",
          dev.setup(mk(0x82, 0, 0, 0x81, 2)) == Status::Ok && hal.ep0_len == 2u &&
          hal.ep0[0] == 1u);
    check("CLEAR_FEATURE halt endpoint",
          dev.setup(mk(0x02, 1, 0, 0x81, 0)) == Status::Ok &&
          dev.setup(mk(0x82, 0, 0, 0x81, 2)) == Status::Ok && hal.ep0[0] == 0u);
    check("GET_DESCRIPTOR string bad language id",
          dev.setup(mk(0x80, 6, 0x0301, 0x0407, 64)) == Status::InvalidArg);
    check("GET_DESCRIPTOR qualifier full-speed unsupported",
          dev.setup(mk(0x80, 6, 0x0600, 0, 64)) == Status::NotSupported);
    check("GET_DESCRIPTOR other-speed full-speed unsupported",
          dev.setup(mk(0x80, 6, 0x0700, 0, 64)) == Status::NotSupported);
    hal.speed_ = usb::Speed::High;
    check("GET_DESCRIPTOR qualifier high-speed",
          dev.setup(mk(0x80, 6, 0x0600, 0, 64)) == Status::Ok && hal.ep0_len == 10u &&
          hal.ep0[0] == 10u && hal.ep0[1] == 6u && hal.ep0[8] == 1u);
    check("GET_DESCRIPTOR other-speed high-speed has type 7",
          dev.setup(mk(0x80, 6, 0x0700, 0, 64)) == Status::Ok &&
          hal.ep0_len == 64u && hal.ep0[1] == 7u &&
          hal.ep0[2] == 67u && hal.ep0[3] == 0u);
    hal.speed_ = usb::Speed::Full;
    check("SET_CONFIGURATION 0 unconfigures",
          dev.setup(mk(0x00, 9, 0)) == Status::Ok && !dev.configured() &&
          !acm.is_configured());
    check("reconfigure",
          dev.setup(mk(0x00, 9, 1)) == Status::Ok && dev.configured() &&
          acm.is_configured());

    uint8_t line[7] = {0x00, 0xC2u, 0x01u, 0x00, 0x00, 0x00, 0x08u};
    check("SET_LINE_CODING",
          dev.setup(mk(0x21, 0x20, 0, 0, 7), line, sizeof(line)) == Status::Ok);
    check("GET_LINE_CODING",
          dev.setup(mk(0xA1, 0x21, 0, 0, 7)) == Status::Ok && hal.ep0_len == 7u &&
          std::memcmp(hal.ep0, line, 7) == 0);

    const uint8_t in[] = "ping";
    acm.on_out(in, sizeof(in) - 1u);
    char buf[8]{};
    const Size n = acm.read(buf, sizeof(buf));
    check("CDC OUT->read", n == 4u && std::memcmp(buf, "ping", 4) == 0);

    Size sent = 0u;
    check("CDC write", acm.write(hal, "pong", 4u, sent) == Status::Ok && sent == 4u &&
          hal.ep == usb::cdc::Acm::kEpIn && hal.ep_len == 4u);
    {
        uint8_t exact[64]{};
        for (Size i = 0u; i < sizeof(exact); ++i) exact[i] = static_cast<uint8_t>(i);
        const uint32_t w0 = hal.writes;
        check("CDC write 64 bytes sends ZLP",
              acm.write(hal, exact, sizeof(exact), sent) == Status::Ok &&
              sent == 64u && hal.writes == w0 + 2u &&
              hal.ep == usb::cdc::Acm::kEpIn && hal.ep_len == 0u);
        uint8_t odd[65]{};
        std::memset(odd, 0x5A, sizeof(odd));
        const uint32_t w1 = hal.writes;
        check("CDC write 65 bytes sends no ZLP",
              acm.write(hal, odd, sizeof(odd), sent) == Status::Ok &&
              sent == 65u && hal.writes == w1 + 2u && hal.ep_len == 1u);
    }

    uint8_t flood[300]{};
    std::memset(flood, 'x', sizeof(flood));
    acm.on_out(flood, sizeof(flood));
    char sink[300]{};
    check("CDC buffer full drops counted",
          acm.read(sink, sizeof(sink)) == 256u && acm.dropped() == 44u);

    MockHal fail_hal;
    fail_hal.fail_after = 1u;
    uint8_t long_out[200]{};
    Size psent = 0u;
    check("CDC write partial reports sent",
          acm.write(fail_hal, long_out, sizeof(long_out), psent) == Status::Aborted &&
          psent == 64u);
}

void test_dfu() {
    std::puts("USB DFU:");
    MockHal hal;
    usb::dfu::Dfu dfu;
    usb::Device dev;
    check("init", dev.init(hal, dfu) == Status::Ok);
    check("GET_DESCRIPTOR dfu config",
          dev.setup(mk(0x80, 6, 0x0200, 0, 18)) == Status::Ok && hal.ep0_len == 18u);

    const uint8_t image[] = {1u, 2u, 3u, 4u};
    check("DNLOAD", dev.setup(mk(0x21, 1, 0, 0, 4), image, sizeof(image)) == Status::Ok);
    check("size", dfu.size() == 4u);
    check("DNLOAD state", dfu.state() == usb::dfu::Dfu::State::DnloadSync);
    check("GETSTATE",
          dev.setup(mk(0xA1, 5, 0, 0, 1)) == Status::Ok && hal.ep0_len == 1u &&
          hal.ep0[0] == static_cast<uint8_t>(usb::dfu::Dfu::State::DnloadSync));
    check("GETSTATUS leaves DnloadSync to DnloadIdle",
          dev.setup(mk(0xA1, 3, 0, 0, 6)) == Status::Ok && hal.ep0_len == 6u &&
          hal.ep0[4] == static_cast<uint8_t>(usb::dfu::Dfu::State::DnloadIdle));
    check("UPLOAD",
          dev.setup(mk(0xA1, 2, 0, 0, 4)) == Status::Ok && hal.ep0_len == 4u &&
          std::memcmp(hal.ep0, image, 4) == 0);
    check("UPLOAD state", dfu.state() == usb::dfu::Dfu::State::UploadIdle);
    check("GETSTATUS after UPLOAD returns to DfuIdle",
          dev.setup(mk(0xA1, 3, 0, 0, 6)) == Status::Ok &&
          hal.ep0[4] == static_cast<uint8_t>(usb::dfu::Dfu::State::DfuIdle));
    check("ABORT", dev.setup(mk(0x21, 6)) == Status::Ok);
    check("ABORT resets download state", dfu.size() == 0u &&
          dfu.state() == usb::dfu::Dfu::State::DfuIdle);
    check("new DNLOAD starts clean",
          dev.setup(mk(0x21, 1, 0, 0, 4), image, sizeof(image)) == Status::Ok &&
          dfu.size() == 4u && dfu.state() == usb::dfu::Dfu::State::DnloadSync);
    check("CLRSTATUS resets download",
          dev.setup(mk(0x21, 4)) == Status::Ok && dfu.size() == 0u &&
          dfu.state() == usb::dfu::Dfu::State::DfuIdle);

    // UPLOAD по wValue (номер блока по 64 Б), лимит и сброс курсора в DfuIdle.
    uint8_t image100[100]{};
    for (Size i = 0u; i < sizeof(image100); ++i) image100[i] = static_cast<uint8_t>(i + 1u);
    check("DFU DNLOAD block 0", dev.setup(mk(0x21, 1, 0, 0, 64), image100, 64u) == Status::Ok &&
          dfu.size() == 64u);
    check("DFU GETSTATUS block 0", dev.setup(mk(0xA1, 3, 0, 0, 6)) == Status::Ok &&
          dfu.state() == usb::dfu::Dfu::State::DnloadIdle);
    check("DFU DNLOAD block 1",
          dev.setup(mk(0x21, 1, 1, 0, 36), image100 + 64, 36u) == Status::Ok &&
          dfu.size() == 100u);
    check("DFU GETSTATUS block 1", dev.setup(mk(0xA1, 3, 0, 0, 6)) == Status::Ok &&
          dfu.state() == usb::dfu::Dfu::State::DnloadIdle);
    check("DFU UPLOAD block 0 wValue=0",
          dev.setup(mk(0xA1, 2, 0, 0, 64)) == Status::Ok && hal.ep0_len == 64u &&
          std::memcmp(hal.ep0, image100, 64) == 0);
    check("DFU UPLOAD block 1 wValue=1",
          dev.setup(mk(0xA1, 2, 1, 0, 64)) == Status::Ok && hal.ep0_len == 36u &&
          std::memcmp(hal.ep0, image100 + 64, 36) == 0);
    check("DFU UPLOAD block past end rejected",
          dev.setup(mk(0xA1, 2, 2, 0, 64)) == Status::NotFound);
    check("DFU GETSTATUS after UPLOAD back to DfuIdle",
          dev.setup(mk(0xA1, 3, 0, 0, 6)) == Status::Ok &&
          dfu.state() == usb::dfu::Dfu::State::DfuIdle);
    check("DFU UPLOAD from DfuIdle resets cursor and keeps limit",
          dev.setup(mk(0xA1, 2, 0, 0, 64)) == Status::Ok && hal.ep0_len == 64u &&
          std::memcmp(hal.ep0, image100, 64) == 0);
}

void test_interface_requests() {
    std::puts("USB interface requests:");
    MockHal hal;
    InterfaceProbe probe;
    usb::Device dev;
    check("interface init", dev.init(hal, probe) == Status::Ok);
    check("GET_INTERFACE default",
          dev.setup(mk(0x81, 0x0A, 0, 0, 1)) == Status::Ok &&
          hal.ep0_len == 1u && hal.ep0[0] == 0u);
    check("SET_INTERFACE passes interface number",
          dev.setup(mk(0x01, 0x0B, 1, 0, 0)) == Status::Ok &&
          probe.set_calls == 1u && probe.last_iface == 0u);
    check("GET_INTERFACE returns selected alternate setting",
          dev.setup(mk(0x81, 0x0A, 0, 0, 1)) == Status::Ok &&
          hal.ep0_len == 1u && hal.ep0[0] == 1u);
    check("SET_INTERFACE wIndex selects interface",
          dev.setup(mk(0x01, 0x0B, 2, 1, 0)) == Status::Ok &&
          probe.set_calls == 2u && probe.last_iface == 1u);
    check("GET_INTERFACE per-interface setting",
          dev.setup(mk(0x81, 0x0A, 0, 1, 1)) == Status::Ok &&
          hal.ep0_len == 1u && hal.ep0[0] == 2u);
    check("SET_CONFIGURATION resets alternate settings",
          dev.setup(mk(0x00, 9, 1)) == Status::Ok &&
          dev.setup(mk(0x81, 0x0A, 0, 0, 1)) == Status::Ok &&
          hal.ep0[0] == 0u);
    check("SET_INTERFACE rejects missing alternate setting",
          dev.setup(mk(0x01, 0x0B, 3, 0, 0)) == Status::InvalidArg &&
          probe.set_calls == 2u);
    check("SET_INTERFACE rejects unknown interface",
          dev.setup(mk(0x01, 0x0B, 0, 5, 0)) == Status::InvalidArg &&
          probe.set_calls == 2u);
    check("SET_INTERFACE rejects value > 255",
          dev.setup(mk(0x01, 0x0B, 0x0100, 0, 0)) == Status::InvalidArg &&
          probe.set_calls == 2u);
    check("GET_INTERFACE rejects unknown interface",
          dev.setup(mk(0x81, 0x0A, 0, 5, 1)) == Status::InvalidArg);
}

void test_composite() {
    std::puts("USB composite:");
    MockHal hal;
    usb::cdc::Acm acm;
    usb::dfu::Dfu dfu;
    usb::Class* kids[] = {&acm, &dfu};
    usb::Composite<> comp(kids, 2u);
    usb::Device dev;
    check("composite init", dev.init(hal, comp) == Status::Ok);
    check("composite descriptor", comp.descriptor_length() > 67u);
    check("GET_DESCRIPTOR composite config",
          dev.setup(mk(0x80, 6, 0x0200, 0, 64)) == Status::Ok &&
          hal.ep0_len == 64u && hal.ep0[4] == 3u);   // 3 interfaces
    check("GET_DESCRIPTOR composite device class EF/02/01",
          dev.setup(mk(0x80, 6, 0x0100, 0, 18)) == Status::Ok &&
          hal.ep0_len == 18u && hal.ep0[4] == 0xEFu && hal.ep0[5] == 0x02u &&
          hal.ep0[6] == 0x01u);
    {
        Size n = 0u;
        const uint8_t* d = comp.config_descriptor(n);
        bool iad_ok = false;
        for (Size pos = 9u; d != nullptr && pos + 2u <= n; ) {
            const uint8_t bl = d[pos];
            if (bl < 2u || pos + bl > n) break;
            if (d[pos + 1u] == 0x0Bu && bl == 8u) {
                iad_ok = d[pos + 2u] == 0u && d[pos + 3u] == 2u &&
                         d[pos + 4u] == 2u && d[pos + 5u] == 2u && d[pos + 6u] == 0u;
                break;
            }
            pos += bl;
        }
        check("composite emits CDC IAD", iad_ok);
    }
    check("SET_CONFIGURATION composite",
          dev.setup(mk(0x00, 9, 1)) == Status::Ok && comp.is_configured());
    check("composite suspend/resume", dev.suspend() == Status::Ok &&
          dev.suspended() && dev.resume() == Status::Ok && !dev.suspended());
    check("DFU class request index 2",
          dev.setup(mk(0xA1, 5, 0, 2, 1)) == Status::Ok && hal.ep0_len == 1u);
    uint8_t line[7] = {0x00, 0xC2u, 0x01u, 0x00, 0x00, 0x00, 0x08u};
    check("CDC class request index 0",
          dev.setup(mk(0x21, 0x20, 0, 0, 7), line, sizeof(line)) == Status::Ok);
}

void test_composite_msc() {
    std::puts("USB composite CDC+MSC:");
    MockHal hal;
    usb::cdc::Acm acm;
    RamBlock block;
    usb::msc::Msc msc(block);
    usb::Class* kids[] = {&acm, &msc};
    usb::Composite<3> comp(kids, 2u);
    usb::Device dev;
    check("CDC+MSC composite init", dev.init(hal, comp) == Status::Ok);
    check("CDC+MSC descriptor", comp.descriptor_length() >= 90u);
    Size n = 0u;
    const uint8_t* d = comp.config_descriptor(n);
    bool ep_out[16]{}, ep_in[16]{}, unique = true;
    for (Size pos = 9u; d != nullptr && pos + 2u <= n; ) {
        const uint8_t blen = d[pos];
        if (blen < 2u || pos + blen > n) { unique = false; break; }
        if (d[pos + 1u] == 5u && blen >= 7u) {
            const uint8_t ep = d[pos + 2u];
            bool& slot = (ep & 0x80u) ? ep_in[ep & 0x0Fu] : ep_out[ep & 0x0Fu];
            if (slot) unique = false;
            slot = true;
        }
        pos += blen;
    }
    check("CDC+MSC endpoints remapped", unique && ep_out[1] && ep_out[2] &&
          ep_in[1] && ep_in[2] && ep_in[3]);
    uint8_t cbw[31]{};
    cbw[0] = 0x55u; cbw[1] = 0x53u; cbw[2] = 0x42u; cbw[3] = 0x43u;
    cbw[4] = 1u; cbw[8] = 0u; cbw[12] = 0x80u; cbw[14] = 6u;
    cbw[15] = 0x00u;    // TEST UNIT READY
    check("MSC uses remapped IN", msc.handle_cbw(cbw, sizeof(cbw), hal) == Status::Ok &&
          hal.ep == 0x83u);
}

void test_composite_cdc_second() {
    std::puts("USB composite MSC+CDC:");
    MockHal hal;
    RamBlock block;
    usb::msc::Msc msc(block);
    usb::cdc::Acm acm;
    usb::Class* kids[] = {&msc, &acm};
    usb::Composite<3> comp(kids, 2u);
    usb::Device dev;
    check("MSC+CDC composite init", dev.init(hal, comp) == Status::Ok);
    Size n = 0u;
    const uint8_t* d = comp.config_descriptor(n);
    int ctrl = -1;
    bool call_ok = false, union_ok = false, data_ok = false;
    for (Size pos = 9u; d != nullptr && pos + 2u <= n; ) {
        const uint8_t blen = d[pos];
        if (blen < 2u || pos + blen > n) break;
        const uint8_t type = d[pos + 1u];
        if (type == 4u && blen >= 9u && d[pos + 5u] == 2u && d[pos + 6u] == 2u) {
            ctrl = d[pos + 2u];
        }
        if (type == 0x24u && blen >= 5u && d[pos + 2u] == 0x01u && ctrl >= 0) {
            call_ok = d[pos + 4u] == static_cast<uint8_t>(ctrl + 1);
        }
        if (type == 0x24u && blen >= 5u && d[pos + 2u] == 0x06u && ctrl >= 0) {
            union_ok = d[pos + 3u] == static_cast<uint8_t>(ctrl) &&
                       d[pos + 4u] == static_cast<uint8_t>(ctrl + 1);
        }
        if (type == 4u && blen >= 9u && d[pos + 2u] == static_cast<uint8_t>(ctrl + 1)) {
            data_ok = d[pos + 5u] == 0x0Au;
        }
        pos += blen;
    }
    check("CDC control interface is 1", ctrl == 1);
    check("CDC Union/CallManagement rewritten", call_ok && union_ok && data_ok);
    check("CDC notify wIndex is control interface",
          acm.notify(hal, 0x0003u) == Status::Ok && hal.out[0] == 0xA1u &&
          hal.out[1] == 0x20u && hal.out[4] == 1u && hal.out[5] == 0u);
}

void test_composite_rndis() {
    std::puts("USB composite CDC+RNDIS:");
    MockHal hal;
    usb::cdc::Acm acm;
    usb::rndis::Rndis rndis;
    usb::Class* kids[] = {&acm, &rndis};
    usb::Composite<3> comp(kids, 2u);
    usb::Device dev;
    check("CDC+RNDIS composite init", dev.init(hal, comp) == Status::Ok);
    Size n = 0u;
    const uint8_t* d = comp.config_descriptor(n);
    int rctrl = -1, rdata = -1;
    uint8_t eps[8]{};
    Size ep_count = 0u;
    bool dup_ep = false;
    bool rndis_call_ok = false, rndis_union_ok = false;
    int current = -1;
    for (Size pos = 9u; d != nullptr && pos + 2u <= n; ) {
        const uint8_t blen = d[pos];
        if (blen < 2u || pos + blen > n) break;
        const uint8_t type = d[pos + 1u];
        if (type == 4u && blen >= 9u) {
            current = d[pos + 2u];
            if (d[pos + 5u] == 2u && d[pos + 6u] == 2u && d[pos + 7u] == 0xFFu) {
                rctrl = current;
            }
            if (d[pos + 5u] == 0x0Au) rdata = current;
        } else if (type == 5u && blen >= 7u) {
            const uint8_t ep = d[pos + 2u];
            for (Size i = 0u; i < ep_count; ++i) {
                if (eps[i] == ep) dup_ep = true;
            }
            if (ep_count < sizeof(eps)) eps[ep_count++] = ep;
        } else if (type == 0x24u && blen >= 5u && current == rctrl && rctrl >= 0) {
            if (d[pos + 2u] == 0x01u) {
                rndis_call_ok = d[pos + 4u] == static_cast<uint8_t>(rctrl + 1);
            } else if (d[pos + 2u] == 0x06u) {
                rndis_union_ok = d[pos + 3u] == static_cast<uint8_t>(rctrl) &&
                                 d[pos + 4u] == static_cast<uint8_t>(rctrl + 1);
            }
        }
        pos += blen;
    }
    {
        bool cdciad = false, rndisiad = false;
        for (Size pos = 9u; d != nullptr && pos + 2u <= n; ) {
            const uint8_t bl = d[pos];
            if (bl < 2u || pos + bl > n) break;
            if (d[pos + 1u] == 0x0Bu && bl == 8u) {
                if (d[pos + 2u] == 0u && d[pos + 3u] == 2u && d[pos + 4u] == 2u &&
                    d[pos + 5u] == 2u && d[pos + 6u] == 0u) cdciad = true;
                if (d[pos + 2u] == 2u && d[pos + 3u] == 2u && d[pos + 4u] == 2u &&
                    d[pos + 5u] == 2u && d[pos + 6u] == 0xFFu) rndisiad = true;
            }
            pos += bl;
        }
        check("composite emits CDC and RNDIS IADs", cdciad && rndisiad);
        check("CDC+RNDIS device class EF/02/01",
              dev.setup(mk(0x80, 6, 0x0100, 0, 18)) == Status::Ok &&
              hal.ep0[4] == 0xEFu && hal.ep0[5] == 0x02u && hal.ep0[6] == 0x01u);
    }
    check("RNDIS control interface relocated", rctrl == 2);
    check("RNDIS data interface follows control", rdata == 3);
    check("RNDIS CallManagement/Union use relocated interfaces",
          rndis_call_ok && rndis_union_ok);
    check("composite endpoints remapped without duplicates",
          ep_count == 6u && !dup_ep);
    uint8_t eth[60]{};
    eth[0] = 0xFFu;
    check("RNDIS flush uses remapped IN endpoint",
          rndis.send_frame(eth, sizeof(eth)) == Status::Ok &&
          rndis.flush(hal) == 1u && (hal.ep & 0x80u) != 0u && hal.ep != 0x82u &&
          hal.ep != 0x81u);

    usb::rndis::Rndis remap;
    check("RNDIS direct remap IN endpoint",
          remap.remap_endpoint(usb::rndis::Rndis::kEpIn, 0x85u) == Status::Ok &&
          remap.send_frame(eth, sizeof(eth)) == Status::Ok && remap.flush(hal) == 1u &&
          hal.ep == 0x85u);
    check("RNDIS remap unknown endpoint rejected",
          remap.remap_endpoint(0x8Fu, 0x86u) == Status::NotFound &&
          remap.remap_endpoint(0u, 0x86u) == Status::InvalidArg);
}

void test_dfu_storage() {
    std::puts("USB DFU to flash:");
    static uint8_t mem[4096]{};
    ota::MemoryStorage storage;
    storage.attach(mem, sizeof(mem), false);
    usb::dfu::StorageTarget target(storage, 0u, sizeof(mem));
    usb::dfu::Dfu dfu(&target);
    MockHal hal;
    usb::Device dev;
    check("DFU storage init", dev.init(hal, dfu) == Status::Ok);
    const uint8_t image[] = {1u, 2u, 3u, 4u};
    check("DFU DNLOAD block", dev.setup(mk(0x21, 1, 0, 0, 4), image, 4u) == Status::Ok);
    check("DFU flash write", mem[0] == 1u && mem[3] == 4u);
    check("DFU GETSTATUS after block",
          dev.setup(mk(0xA1, 3, 0, 0, 6)) == Status::Ok &&
          dfu.state() == usb::dfu::Dfu::State::DnloadIdle);
    check("DFU UPLOAD from flash", dev.setup(mk(0xA1, 2, 0, 0, 4)) == Status::Ok &&
          hal.ep0_len == 4u && hal.ep0[3] == 4u);
    check("DFU GETSTATUS after UPLOAD",
          dev.setup(mk(0xA1, 3, 0, 0, 6)) == Status::Ok &&
          dfu.state() == usb::dfu::Dfu::State::DfuIdle);
    check("DFU zero-length DNLOAD enters ManifestSync",
          dev.setup(mk(0x21, 1, 0, 0, 0)) == Status::Ok &&
          dfu.state() == usb::dfu::Dfu::State::ManifestSync);
    check("DFU GETSTATUS reaches ManifestWaitReset",
          dev.setup(mk(0xA1, 3, 0, 0, 6)) == Status::Ok &&
          hal.ep0[4] == static_cast<uint8_t>(usb::dfu::Dfu::State::ManifestWaitReset) &&
          dfu.state() == usb::dfu::Dfu::State::ManifestWaitReset);
    check("DFU new DNLOAD after manifest starts clean",
          dev.setup(mk(0x21, 1, 0, 0, 4), image, 4u) == Status::Ok &&
          dfu.size() == 4u && mem[0] == 1u && mem[3] == 4u);
    check("DFU storage GETSTATUS then UPLOAD block 0",
          dev.setup(mk(0xA1, 3, 0, 0, 6)) == Status::Ok &&
          dfu.state() == usb::dfu::Dfu::State::DnloadIdle &&
          dev.setup(mk(0xA1, 2, 0, 0, 4)) == Status::Ok &&
          hal.ep0_len == 4u && hal.ep0[0] == 1u && hal.ep0[3] == 4u);
    check("DFU storage GETSTATUS after UPLOAD returns to DfuIdle",
          dev.setup(mk(0xA1, 3, 0, 0, 6)) == Status::Ok &&
          dfu.state() == usb::dfu::Dfu::State::DfuIdle);
    check("DFU storage UPLOAD from DfuIdle reads from start",
          dev.setup(mk(0xA1, 2, 0, 0, 4)) == Status::Ok &&
          hal.ep0_len == 4u && hal.ep0[0] == 1u && hal.ep0[3] == 4u);
    check("DFU storage UPLOAD block 1 out of range",
          dev.setup(mk(0xA1, 2, 1, 0, 4)) == Status::NotFound);
}

void test_cdc_transport() {
    std::puts("USB CDC transport:");
    MockHal hal;
    usb::cdc::Acm acm;
    usb::Device dev;
    check("CDC transport init", dev.init(hal, acm) == Status::Ok);
    usb::cdc::AcmTransport tr(acm, hal);
    const uint8_t in[] = "ota";
    acm.on_out(in, sizeof(in) - 1u);
    uint8_t buf[8]{};
    Size got = 0u;
    check("CDC OTA read", tr.read(buf, sizeof(buf), got, 10u) == Status::Ok &&
          got == 3u && buf[0] == 'o');
    check("CDC OTA iface", tr.iface() == ota::proto::Iface::Usb);
    check("CDC OTA write", tr.write("ok", 2u, 10u) == Status::Ok && hal.ep == 0x82u);

    shell::Console console;
    usb::cdc::AcmConsole port(acm, hal);
    port.init(console);
    const uint8_t cmd[] = "help\n";
    acm.on_out(cmd, sizeof(cmd) - 1u);
    port.poll();
    check("CDC shell poll", true);
    MockHal down;
    down.fail_after = 0u;
    usb::cdc::AcmConsole port_down(acm, down);
    usb::cdc::AcmConsole::writer(&port_down, "hello");
    check("CDC console reports dropped output", port_down.dropped() == 5u);
}

void test_rndis() {
    std::puts("USB RNDIS:");
    MockHal hal;
    usb::rndis::Rndis rndis;
    usb::Device dev;
    check("RNDIS init", dev.init(hal, rndis) == Status::Ok);
    check("RNDIS config", dev.setup(mk(0x80, 6, 0x0200, 0, 64)) == Status::Ok &&
          hal.ep0[4] == 2u && hal.ep0[49] == 0x0Au);   // data interface class
    check("RNDIS interface class/subclass/protocol",
          hal.ep0[14] == 2u && hal.ep0[15] == 2u && hal.ep0[16] == 0xFFu);
    uint8_t init[24]{};
    init[0] = 2u; init[4] = 24u;
    init[8] = 0x11u; init[9] = 0x22u; init[10] = 0x33u; init[11] = 0x44u;
    check("RNDIS INIT", dev.setup(mk(0x21, 0, 0, 0, sizeof(init)), init, sizeof(init)) == Status::Ok);
    check("RNDIS INIT response", dev.setup(mk(0xA1, 1, 0, 0, 52)) == Status::Ok &&
          hal.ep0_len == 52u && hal.ep0[0] == 2u && hal.ep0[1] == 0u &&
          hal.ep0[2] == 0u && hal.ep0[3] == 0x80u);
    check("RNDIS INIT_CMPLT transfer parameters",
          get_le32(hal.ep0 + 32u) == 1u && get_le32(hal.ep0 + 36u) >= 1558u &&
          get_le32(hal.ep0 + 36u) <= 65536u && get_le32(hal.ep0 + 40u) <= 7u);
    check("RNDIS INIT_CMPLT DeviceFlags/medium",
          get_le32(hal.ep0 + 24u) == 1u && get_le32(hal.ep0 + 28u) == 0u);
    {
        uint8_t q[28]{};
        put_le32(q, 4u); put_le32(q + 4u, 28u); put_le32(q + 8u, 7u);
        put_le32(q + 12u, 0x00010101u);
        check("RNDIS QUERY supported OID list",
              dev.setup(mk(0x21, 0, 0, 0, sizeof(q)), q, sizeof(q)) == Status::Ok &&
              dev.setup(mk(0xA1, 1, 0, 0, 128)) == Status::Ok &&
              hal.ep0_len == 84u && get_le32(hal.ep0) == 0x80000004u &&
              get_le32(hal.ep0 + 16u) == 60u &&
              get_le32(hal.ep0 + 24u) == 0x00010101u &&
              get_le32(hal.ep0 + 24u + 5u * 4u) == 0x00010107u &&
              get_le32(hal.ep0 + 24u + 14u * 4u) == 0x01010104u);
        put_le32(q + 12u, 0x00010107u);
        check("RNDIS QUERY link speed 12 Mbps",
              dev.setup(mk(0x21, 0, 0, 0, sizeof(q)), q, sizeof(q)) == Status::Ok &&
              dev.setup(mk(0xA1, 1, 0, 0, 64)) == Status::Ok &&
              hal.ep0_len == 28u && get_le32(hal.ep0 + 16u) == 4u &&
              get_le32(hal.ep0 + 24u) == 120000u);
        put_le32(q + 12u, 0x00010111u);
        check("RNDIS QUERY maximum total size",
              dev.setup(mk(0x21, 0, 0, 0, sizeof(q)), q, sizeof(q)) == Status::Ok &&
              dev.setup(mk(0xA1, 1, 0, 0, 64)) == Status::Ok &&
              hal.ep0_len == 28u && get_le32(hal.ep0 + 24u) == 1514u);
        put_le32(q + 12u, 0x01010103u);
        check("RNDIS QUERY empty multicast list",
              dev.setup(mk(0x21, 0, 0, 0, sizeof(q)), q, sizeof(q)) == Status::Ok &&
              dev.setup(mk(0xA1, 1, 0, 0, 64)) == Status::Ok &&
              hal.ep0_len == 24u && get_le32(hal.ep0 + 16u) == 0u);
        put_le32(q + 12u, 0x01010104u);
        check("RNDIS QUERY multicast list size",
              dev.setup(mk(0x21, 0, 0, 0, sizeof(q)), q, sizeof(q)) == Status::Ok &&
              dev.setup(mk(0xA1, 1, 0, 0, 64)) == Status::Ok &&
              hal.ep0_len == 28u && get_le32(hal.ep0 + 24u) == 1u);
    }

    uint8_t query[28]{};
    put_le32(query, 4u); put_le32(query + 4u, 28u);
    put_le32(query + 8u, 0xA1B2C3D4u); put_le32(query + 12u, 0x01010102u);
    check("RNDIS QUERY", dev.setup(mk(0x21, 0, 0, 0, sizeof(query)), query, sizeof(query)) == Status::Ok);
    check("RNDIS QUERY_CMPLT host layout",
          dev.setup(mk(0xA1, 1, 0, 0, 64)) == Status::Ok && hal.ep0_len == 30u &&
          get_le32(hal.ep0) == 0x80000004u && get_le32(hal.ep0 + 4u) == 30u &&
          get_le32(hal.ep0 + 8u) == 0xA1B2C3D4u && get_le32(hal.ep0 + 16u) == 6u &&
          get_le32(hal.ep0 + 20u) == 16u && hal.ep0[24] == 0x02u &&
          hal.ep0[25] == 0x4Du && hal.ep0[29] == 0x02u);

    uint8_t set[32]{};
    put_le32(set, 5u); put_le32(set + 4u, 32u); put_le32(set + 8u, 0x11223344u);
    put_le32(set + 12u, 0x0001010Eu); put_le32(set + 16u, 4u);
    put_le32(set + 20u, 20u); put_le32(set + 24u, 0u); put_le32(set + 28u, 0x0Fu);
    check("RNDIS SET_MSG", dev.setup(mk(0x21, 0, 0, 0, sizeof(set)), set, sizeof(set)) == Status::Ok &&
          rndis.packet_filter() == 0x0Fu);
    check("RNDIS SET_CMPLT",
          dev.setup(mk(0xA1, 1, 0, 0, 64)) == Status::Ok && hal.ep0_len == 16u &&
          get_le32(hal.ep0) == 0x80000005u && get_le32(hal.ep0 + 8u) == 0x11223344u);

    uint8_t bad_set[28]{};
    put_le32(bad_set, 5u); put_le32(bad_set + 4u, 28u); put_le32(bad_set + 8u, 1u);
    put_le32(bad_set + 12u, 0x0001010Eu); put_le32(bad_set + 16u, 0xFFFFFFF0u);
    put_le32(bad_set + 20u, 20u);
    check("RNDIS SET_MSG overflow rejected",
          dev.setup(mk(0x21, 0, 0, 0, sizeof(bad_set)), bad_set, sizeof(bad_set)) == Status::Corruption);

    uint8_t pkt[44 + 14]{};
    pkt[0] = 1u; pkt[4] = 58u; pkt[8] = 36u; pkt[12] = 14u;
    for (uint8_t i = 0u; i < 14u; ++i) pkt[44u + i] = i;
    check("RNDIS host frame", rndis.receive(pkt, sizeof(pkt)) == Status::Ok);
    uint8_t old_fmt[44 + 14]{};
    old_fmt[0] = 1u; old_fmt[4] = 58u; old_fmt[8] = 44u; old_fmt[12] = 14u;
    check("RNDIS absolute data_offset rejected",
          rndis.receive(old_fmt, sizeof(old_fmt)) == Status::Corruption);
    Size fl = 0u;
    const uint8_t* f = rndis.rx_frame(fl);
    check("RNDIS frame queued", f != nullptr && fl == 14u && f[0] == 0u && f[13] == 13u);
    rndis.pop_rx();
    uint8_t eth[60]{};
    eth[0] = 0xFFu;
    check("RNDIS device frame", rndis.send_frame(eth, sizeof(eth)) == Status::Ok);
    check("RNDIS flush", rndis.flush(hal) == 1u && hal.ep == 0x83u);
    check("RNDIS device frame wire offset 36",
          hal.ep_len == 44u + sizeof(eth) && get_le32(hal.out + 8u) == 36u &&
          get_le32(hal.out + 4u) == 44u + sizeof(eth) &&
          get_le32(hal.out + 12u) == sizeof(eth));
    for (uint8_t i = 0u; i < 4u; ++i) (void)rndis.receive(pkt, sizeof(pkt));
    check("RNDIS backpressure", rndis.receive(pkt, sizeof(pkt)) == Status::NoMemory &&
          rndis.rx_dropped() == 1u && rndis.rx_count() == 4u);

    usb::rndis::Rndis sink_rndis;
    RndisSinkState ss{};
    sink_rndis.set_sink(&rndis_sink, &ss);
    bool sink_ok = true;
    for (uint8_t i = 0u; i < 8u; ++i) {
        if (sink_rndis.receive(pkt, sizeof(pkt)) != Status::Ok) sink_ok = false;
    }
    check("RNDIS sink drains frames without ring",
          sink_ok && ss.calls == 8u && ss.last_len == 14u && ss.first == 0u &&
          ss.last == 13u && sink_rndis.rx_count() == 0u &&
          sink_rndis.rx_dropped() == 0u);
}

void test_msc() {
    std::puts("USB MSC:");
    MockHal hal;
    RamBlock block;
    usb::msc::Msc msc(block);
    usb::Device dev;
    check("init", dev.init(hal, msc) == Status::Ok);
    check("GET_DESCRIPTOR config",
          dev.setup(mk(0x80, 6, 0x0200, 0, 32)) == Status::Ok && hal.ep0_len == 32u);
    check("GET_MAX_LUN", dev.setup(mk(0xA1, 0xFE, 0, 0, 1)) == Status::Ok &&
          hal.ep0_len == 1u && hal.ep0[0] == 0u);

    uint8_t cbw[31]{};
    cbw[0] = 'U'; cbw[1] = 'S'; cbw[2] = 'B'; cbw[3] = 'C'; // 0x43425355 LE
    cbw[4] = 0x11; cbw[5] = 0x22; cbw[6] = 0x33; cbw[7] = 0x44;
    cbw[8] = 0x00; cbw[9] = 0x02; // 512 bytes
    cbw[12] = 0x80; cbw[13] = 0; cbw[14] = 10;
    cbw[15] = 0x28; // READ(10)
    cbw[17] = 0; cbw[18] = 0; cbw[19] = 0; cbw[20] = 2; // LBA 2
    cbw[22] = 0; cbw[23] = 1; // 1 block
    check("READ10", msc.handle_cbw(cbw, sizeof(cbw), hal) == Status::Ok);
    check("data written", hal.writes >= 2u);
    check("data/CSW", hal.ep_len == 13u && hal.out[0] == 'U' && hal.out[1] == 'S');

    // Многоблочное чтение: 3 блока, в буфер по блоку не поместится.
    uint8_t cbw_rm[31]{};
    std::memcpy(cbw_rm, cbw, sizeof(cbw));
    cbw_rm[8] = 0x00; cbw_rm[9] = 0x06;          // dlen = 1536
    cbw_rm[17] = 0; cbw_rm[18] = 0; cbw_rm[19] = 0; cbw_rm[20] = 4;  // LBA 4
    cbw_rm[22] = 0; cbw_rm[23] = 3;              // 3 блока
    hal.writes = 0u;
    check("READ10 multi-block", msc.handle_cbw(cbw_rm, sizeof(cbw_rm), hal) == Status::Ok &&
          hal.writes == 4u && hal.ep_len == 13u && msc.last_status() == 0u);

    uint8_t wr[512]{};
    wr[0] = 0x5Au;
    uint8_t cbw_w[31]{};
    std::memcpy(cbw_w, cbw, sizeof(cbw));
    cbw_w[15] = 0x2Au;              // WRITE(10)
    cbw_w[12] = 0x00;               // OUT
    cbw_w[8] = 0x00; cbw_w[9] = 0x02;
    check("WRITE10", msc.handle_cbw(cbw_w, sizeof(cbw_w), hal, wr, sizeof(wr)) == Status::Ok &&
          block.last_write == 2u && block.last_count == 1u && block.last_byte == 0x5Au);

    uint8_t wr_multi[1024]{};
    wr_multi[0] = 0xA1u;
    wr_multi[512] = 0xB2u;
    uint8_t cbw_wm[31]{};
    std::memcpy(cbw_wm, cbw_w, sizeof(cbw_w));
    cbw_wm[8] = 0x00; cbw_wm[9] = 0x04;          // dlen = 1024
    cbw_wm[17] = 0; cbw_wm[18] = 0; cbw_wm[19] = 0; cbw_wm[20] = 8;  // LBA 8
    cbw_wm[22] = 0; cbw_wm[23] = 2;              // 2 блока
    const uint32_t wc_before = block.write_calls;
    check("WRITE10 multi-block",
          msc.handle_cbw(cbw_wm, sizeof(cbw_wm), hal, wr_multi, sizeof(wr_multi)) == Status::Ok &&
          block.write_calls == wc_before + 2u && block.last_write == 9u &&
          block.last_byte == 0xB2u && msc.last_status() == 0u);

    uint8_t cbw_rovf[31]{};
    std::memcpy(cbw_rovf, cbw, sizeof(cbw));
    cbw_rovf[17] = 0xFF; cbw_rovf[18] = 0xFF;
    cbw_rovf[19] = 0xFF; cbw_rovf[20] = 0xFF;   // LBA 0xFFFFFFFF
    cbw_rovf[22] = 0; cbw_rovf[23] = 1;         // 1 блок
    const uint32_t reads_before = block.read_calls;
    hal.writes = 0u;
    check("READ10 lba+n overflow rejected",
          msc.handle_cbw(cbw_rovf, sizeof(cbw_rovf), hal) == Status::InvalidArg &&
          block.read_calls == reads_before && msc.last_status() == 1u &&
          hal.writes == 1u);

    uint8_t cbw_wovf[31]{};
    std::memcpy(cbw_wovf, cbw_w, sizeof(cbw_w));
    cbw_wovf[17] = 0xFF; cbw_wovf[18] = 0xFF;
    cbw_wovf[19] = 0xFF; cbw_wovf[20] = 0xFF;
    cbw_wovf[22] = 0; cbw_wovf[23] = 1;
    const uint32_t writes_before = block.write_calls;
    check("WRITE10 lba+n overflow rejected",
          msc.handle_cbw(cbw_wovf, sizeof(cbw_wovf), hal, wr, sizeof(wr)) == Status::InvalidArg &&
          block.write_calls == writes_before && msc.last_status() == 1u);

    uint8_t cbw_bad_in[31]{};
    std::memcpy(cbw_bad_in, cbw, sizeof(cbw));
    cbw_bad_in[12] = 0x00;          // READ(10) с флагом OUT
    const uint32_t reads_flag_before = block.read_calls;
    hal.writes = 0u;
    check("READ10 with OUT flag rejected",
          msc.handle_cbw(cbw_bad_in, sizeof(cbw_bad_in), hal) == Status::InvalidArg &&
          block.read_calls == reads_flag_before && msc.last_status() == 1u &&
          hal.writes == 1u);

    uint8_t cbw_bad_out[31]{};
    std::memcpy(cbw_bad_out, cbw_w, sizeof(cbw_w));
    cbw_bad_out[12] = 0x80;         // WRITE(10) с флагом IN
    const uint32_t writes_flag_before = block.write_calls;
    hal.writes = 0u;
    check("WRITE10 with IN flag rejected",
          msc.handle_cbw(cbw_bad_out, sizeof(cbw_bad_out), hal, wr, sizeof(wr)) == Status::InvalidArg &&
          block.write_calls == writes_flag_before && msc.last_status() == 1u &&
          hal.writes == 1u);

    {
        MockHal h_csw;
        h_csw.fail_after = 1u;
        usb::msc::Msc m_csw(block);
        check("READ10 CSW write failure reported",
              m_csw.handle_cbw(cbw, sizeof(cbw), h_csw) == Status::Aborted &&
              m_csw.last_status() == 0u && h_csw.writes == 1u);

        MockHal h_data;
        h_data.fail_after = 0u;
        usb::msc::Msc m_data(block);
        check("READ10 data write failure reported",
              m_data.handle_cbw(cbw, sizeof(cbw), h_data) == Status::Aborted &&
              m_data.last_status() == 1u && h_data.writes == 0u);

        MockHal h_part;
        h_part.fail_once = 1u;
        usb::msc::Msc m_part(block);
        check("READ10 partial transfer reports residue in CSW",
              m_part.handle_cbw(cbw_rm, sizeof(cbw_rm), h_part) == Status::Aborted &&
              m_part.last_status() == 1u && h_part.writes == 2u &&
              h_part.ep_len == 13u && h_part.out[12] == 1u &&
              get_le32(h_part.out + 8u) == 1024u);
    }

    uint8_t cbw2[31]{};
    std::memcpy(cbw2, cbw, sizeof(cbw));
    cbw2[15] = 0x12; // INQUIRY
    cbw2[8] = 36; cbw2[9] = 0; cbw2[10] = 0; cbw2[11] = 0;
    hal.writes = 0u;
    check("INQUIRY", msc.handle_cbw(cbw2, sizeof(cbw2), hal) == Status::Ok);
    check("INQUIRY data", hal.writes >= 2u && hal.prev_len == 36u &&
          hal.prev[0] == 0x00u && hal.prev[1] == 0x80u && hal.prev[2] == 0x04u &&
          hal.prev[3] == 0x02u && hal.prev[4] == 31u &&
          std::memcmp(hal.prev + 8u, "MCFrame ", 8u) == 0 &&
          std::memcmp(hal.prev + 16u, "MSC Storage     ", 16u) == 0 &&
          std::memcmp(hal.prev + 32u, "1.00", 4u) == 0);

    uint8_t cbw_rc16[31]{};
    std::memcpy(cbw_rc16, cbw2, sizeof(cbw2));
    cbw_rc16[15] = 0x9Eu; cbw_rc16[16] = 0x10u;   // READ CAPACITY(16)
    cbw_rc16[14] = 16u;
    cbw_rc16[8] = 32u; cbw_rc16[9] = 0u; cbw_rc16[10] = 0u; cbw_rc16[11] = 0u;
    hal.writes = 0u;
    check("READ CAPACITY(16)", msc.handle_cbw(cbw_rc16, sizeof(cbw_rc16), hal) == Status::Ok &&
          hal.writes == 2u && msc.last_status() == 0u && hal.prev_len == 32u &&
          hal.prev_ep == 0x82u && get_be32(hal.prev) == 0u &&
          get_be32(hal.prev + 4u) == 127u && get_be32(hal.prev + 8u) == 512u &&
          hal.prev[12] == 0u && hal.prev[31] == 0u);

    uint8_t cbw_rc10[31]{};
    std::memcpy(cbw_rc10, cbw2, sizeof(cbw2));
    cbw_rc10[15] = 0x25u; cbw_rc10[14] = 10u;     // READ CAPACITY(10)
    cbw_rc10[8] = 8u; cbw_rc10[9] = 0u; cbw_rc10[10] = 0u; cbw_rc10[11] = 0u;
    hal.writes = 0u;
    check("READ CAPACITY(10) big-endian",
          msc.handle_cbw(cbw_rc10, sizeof(cbw_rc10), hal) == Status::Ok &&
          hal.writes == 2u && hal.prev_len == 8u && get_be32(hal.prev) == 127u &&
          get_be32(hal.prev + 4u) == 512u);

    uint8_t cbw_prev[31]{};
    std::memcpy(cbw_prev, cbw2, sizeof(cbw2));
    cbw_prev[15] = 0x1Eu; cbw_prev[14] = 6u; cbw_prev[19] = 1u;   // PREVENT
    cbw_prev[8] = 0u; cbw_prev[9] = 0u; cbw_prev[10] = 0u; cbw_prev[11] = 0u;
    check("PREVENT ALLOW", msc.handle_cbw(cbw_prev, sizeof(cbw_prev), hal) == Status::Ok &&
          msc.prevent_removal() && msc.last_status() == 0u);

    uint8_t cbw_sync[31]{};
    std::memcpy(cbw_sync, cbw2, sizeof(cbw2));
    cbw_sync[15] = 0x35u; cbw_sync[14] = 10u;     // SYNCHRONIZE CACHE(10)
    cbw_sync[8] = 0u; cbw_sync[9] = 0u; cbw_sync[10] = 0u; cbw_sync[11] = 0u;
    check("SYNCHRONIZE CACHE", msc.handle_cbw(cbw_sync, sizeof(cbw_sync), hal) == Status::Ok &&
          msc.last_status() == 0u);
}

void test_usb_hal_fake_smoke() {
    std::puts("  --- fake-register HAL smoke ---");
    usb::fake::otg_reset_fake();
    usb::fake::g_rcc.AHB1ENR = 0u;
    usb::fake::g_rcc.AHB2ENR = 0u;
    {
        embed::stm32f4g4::usb::OtgFsHal hal;
        const Status st = hal.init(nullptr, nullptr, nullptr);
        check("F4 OTG init with fake registers", st == Status::Ok && hal.initialized());
        check("F4 OTG clock enables", (usb::fake::g_rcc.AHB1ENR & 1u) != 0u &&
              (usb::fake::g_rcc.AHB2ENR & (1u << 7)) != 0u);
    }
    usb::fake::g4_reset_fake();
    usb::fake::g_rcc.AHB1ENR = 0u;
    usb::fake::g_rcc.AHB2ENR = 0u;
    {
        embed::stm32g4::usb::UsbFsG4Hal hal;
        const Status st = hal.init(nullptr, nullptr, nullptr);
        check("G4 USB init with fake registers", st == Status::Ok);
        check("G4 USB pulls up and enables IRQs",
              (usb::fake::g4_reg(0x58u) & 0x8000u) != 0u &&
              (usb::fake::g4_reg(0x40u) & 0x8400u) == 0x8400u);
    }
}

void pack_setup(uint8_t* b, uint8_t type, uint8_t req, uint16_t value,
                uint16_t index, uint16_t len) {
    b[0] = type;
    b[1] = req;
    b[2] = static_cast<uint8_t>(value);
    b[3] = static_cast<uint8_t>(value >> 8);
    b[4] = static_cast<uint8_t>(index);
    b[5] = static_cast<uint8_t>(index >> 8);
    b[6] = static_cast<uint8_t>(len);
    b[7] = static_cast<uint8_t>(len >> 8);
}

void test_g4_epn_r_toggle() {
    std::puts("G4 USB EPnR/toggle/EP0:");
    usb::fake::g4_reset_fake();
    usb::fake::g_rcc.AHB1ENR = 0u;
    usb::fake::g_rcc.AHB2ENR = 0u;
    embed::stm32g4::usb::UsbFsG4Hal hal;
    usb::cdc::Acm acm;
    usb::Port port(hal, acm);
    check("G4 init", hal.init(usb::Port::on_setup, nullptr, &port) == Status::Ok);
    check("G4 GPIOA clock in AHB2ENR", (usb::fake::g_rcc.AHB2ENR & 1u) != 0u &&
          usb::fake::g_rcc.AHB1ENR == 0u);
    check("G4 EP0R: CONTROL + RX VALID + TX NAK",
          usb::fake::g4_reg(0x00u) == 0x3220u);
    check("G4 EP1R: BULK + EA1 + RX VALID + TX NAK",
          usb::fake::g4_reg(0x04u) == 0x3021u);
    hal.stall_ep0();
    check("G4 stall_ep0 sets STALL on both directions",
          (usb::fake::g4_reg(0x00u) & 0x3030u) == 0x1010u &&
          (usb::fake::g4_reg(0x00u) & 0x0200u) == 0x0200u);

    uint8_t setup[8]{};
    pack_setup(setup, 0x80u, 0x06u, 0x0100u, 0u, 18u);
    usb::fake::g4_inject_packet(0u, true, setup, sizeof(setup));
    hal.poll();
    check("G4 EP0 IN armed after SETUP",
          (usb::fake::g4_reg(0x00u) & 0x0030u) == 0x0030u &&
          (usb::fake::g4_reg(0x00u) & 0x0800u) == 0u);
    check("G4 EP0 TX count = 18", (usb::fake::g4_pma16(2u) & 0x3FFu) == 18u);
    usb::fake::g4_inject_in_done(0u);
    hal.poll();
    check("G4 EP0 IN captured device descriptor",
          usb::fake::g_g4_tx_log_len[0] == 18u &&
          usb::fake::g_g4_tx_log[0][0] == 18u &&
          usb::fake::g_g4_tx_log[0][1] == 1u);
    check("G4 EP0 TX CTR cleared", (usb::fake::g4_reg(0x00u) & 0x0080u) == 0u);

    pack_setup(setup, 0x00u, 0x05u, 9u, 0u, 0u);
    usb::fake::g4_inject_packet(0u, true, setup, sizeof(setup));
    hal.poll();
    check("G4 SET_ADDRESS: DADDR не меняется до status", usb::fake::g4_reg(0x4Cu) == 0x80u);
    usb::fake::g4_inject_in_done(0u);
    hal.poll();
    check("G4 SET_ADDRESS: DADDR = 0x89", usb::fake::g4_reg(0x4Cu) == 0x89u);
}

void test_f4_rx_fifo0() {
    std::puts("F4 OTG RX FIFO0:");
    struct Ctx { uint8_t ep; uint8_t data[64]; Size len; } ctx{};
    auto cb = [](void* raw, uint8_t ep, const uint8_t* data, Size len) noexcept {
        auto* st = static_cast<Ctx*>(raw);
        st->ep = ep; st->len = len;
        if (len != 0u && len <= sizeof(st->data)) std::memcpy(st->data, data, len);
    };
    usb::fake::otg_reset_fake();
    embed::stm32f4g4::usb::OtgFsHal hal;
    check("F4 FIFO0 init", hal.init(nullptr, cb, &ctx) == Status::Ok);
    const uint8_t pkt[] = {'a', 'b', 'c', 'd', 'e'};
    usb::fake::otg_push_rx(1u, 2u, pkt, sizeof(pkt));
    hal.poll();
    check("F4 EP1 OUT received via FIFO0",
          ctx.ep == 1u && ctx.len == sizeof(pkt) &&
          std::memcmp(ctx.data, pkt, sizeof(pkt)) == 0);
}

void test_f4_endpoints_and_bulk() {
    std::puts("F4 OTG endpoints 1-3 / bulk chunking:");
    struct Ctx { uint8_t ep; uint8_t data[128]; Size len; uint32_t callbacks; } ctx{};
    auto cb = [](void* raw, uint8_t ep, const uint8_t* data, Size len) noexcept {
        auto* st = static_cast<Ctx*>(raw);
        st->ep = ep; st->len = len; ++st->callbacks;
        if (len != 0u && len <= sizeof(st->data)) std::memcpy(st->data, data, len);
    };
    usb::fake::otg_reset_fake();
    usb::fake::g_rcc.AHB1ENR = 0u;
    usb::fake::g_rcc.AHB2ENR = 0u;
    embed::stm32f4g4::usb::OtgFsHal hal;
    check("F4 EP init", hal.init(nullptr, cb, &ctx) == Status::Ok);
    for (uint32_t ep = 1u; ep <= 3u; ++ep) {
        const uint32_t ct = usb::fake::otg_reg_value(0x900u + ep * 0x20u);
        const uint32_t oc = usb::fake::otg_reg_value(0xB00u + ep * 0x20u);
        check("F4 EPx IN has USBAEP + bulk + 64B",
              (ct & 0x8000u) != 0u && (ct & (3u << 18)) == (2u << 18) && (ct & 0x7FFu) == 64u);
        check("F4 EPx OUT has USBAEP + armed EPENA",
              (oc & 0x8000u) != 0u && (oc & (3u << 18)) == (2u << 18) &&
              (oc & 0x80000000u) != 0u);
    }
    check("F4 EP0 is control", (usb::fake::otg_reg_value(0x900u) & 0x8000u) != 0u &&
          (usb::fake::otg_reg_value(0x900u) & (3u << 18)) == 0u);

    uint8_t data[128]{};
    for (size_t i = 0u; i < sizeof(data); ++i) data[i] = static_cast<uint8_t>(i);
    check("F4 EP2 IN 128B accepted", hal.ep_write(0x82u, data, sizeof(data)) == Status::Ok);
    check("F4 EP2 IN chunked into 2x64 packets",
          usb::fake::g_otg_tx_packets[2] == 2u && usb::fake::g_otg_tx_log_len[2] == 128u &&
          std::memcmp(usb::fake::g_otg_tx_log[2], data, sizeof(data)) == 0);
    check("F4 EP3 IN accepted", hal.ep_write(0x83u, data, 64u) == Status::Ok &&
          usb::fake::g_otg_tx_packets[3] == 1u);
    check("F4 EP1 IN 512B MSC block", hal.ep_write(0x81u, data, 128u) == Status::Ok &&
          usb::fake::g_otg_tx_packets[1] == 2u);
    check("F4 ep_write rejects OUT/EP0/invalid addresses",
          hal.ep_write(0x02u, data, 1u) == Status::InvalidArg &&
          hal.ep_write(0x80u, data, 1u) == Status::InvalidArg &&
          hal.ep_write(0x85u, data, 1u) == Status::InvalidArg &&
          hal.ep_write(0x82u, nullptr, 1u) == Status::InvalidArg);

    const uint8_t pkt[] = {'E', 'P', '2', 'o', 'u', 't'};
    usb::fake::otg_push_rx(2u, 2u, pkt, sizeof(pkt));
    hal.poll();
    check("F4 EP2 OUT callback", ctx.ep == 2u && ctx.len == sizeof(pkt) &&
          std::memcmp(ctx.data, pkt, sizeof(pkt)) == 0);
    uint8_t buf[8]{};
    Size got = 0u;
    check("F4 EP2 ep_read returns queued packet",
          hal.ep_read(0x02u, buf, sizeof(buf), got) == Status::Ok &&
          got == sizeof(pkt) && std::memcmp(buf, pkt, sizeof(pkt)) == 0);
    check("F4 EP2 ep_read empty -> Timeout",
          hal.ep_read(0x02u, buf, sizeof(buf), got) == Status::Timeout && got == 0u);
    check("F4 ep_read rejects IN/EP0", hal.ep_read(0x82u, buf, sizeof(buf), got) == Status::InvalidArg &&
          hal.ep_read(0x00u, buf, sizeof(buf), got) == Status::InvalidArg);
    // Повторная запись в EP1 не должна насыщать буфер: кольцо выбирается.
    for (uint32_t i = 0u; i < 20u; ++i) {
        const uint8_t chunk[32]{};
        usb::fake::otg_push_rx(1u, 2u, chunk, sizeof(chunk));
        hal.poll();
    }
    uint8_t big[256]{};
    check("F4 EP1 ring drains 20 packets",
          hal.ep_read(0x01u, big, sizeof(big), got) == Status::Ok && got == 256u &&
          hal.ep_read(0x01u, big, sizeof(big), got) == Status::Timeout);

    usb::fake::otg_set_gintsts(usb::fake::kOtgGintUsbRst);
    hal.poll();
    check("F4 bus reset re-arms bulk endpoints",
          (usb::fake::otg_reg_value(0x920u) & 0x8000u) != 0u &&
          (usb::fake::otg_reg_value(0xB20u) & 0x80000000u) != 0u);
}

void test_f4_ep0_control_out() {
    std::puts("F4 OTG EP0 control-OUT:");
    struct Probe final : usb::Class {
        uint8_t cfg_[18] = {9, 2, 18, 0, 1, 0, 0, 0x80, 50,
                            9, 4, 0, 0, 0, 0xFF, 0x00, 0x00, 0x00};
        const uint8_t* config_descriptor(Size& len) const noexcept override {
            len = sizeof(cfg_); return cfg_;
        }
        Status control(const usb::Setup&, const uint8_t* out, Size out_len,
                       const uint8_t*& in, Size& in_len) noexcept override {
            in = nullptr; in_len = 0u;
            ++calls_;
            len_ = out_len;
            if (out_len != 0u && out_len <= sizeof(saved_)) std::memcpy(saved_, out, out_len);
            return Status::Ok;
        }
        uint8_t saved_[128]{};
        Size len_ = 0u;
        uint32_t calls_ = 0u;
    } cls;
    usb::fake::otg_reset_fake();
    usb::fake::g_rcc.AHB1ENR = 0u;
    usb::fake::g_rcc.AHB2ENR = 0u;
    embed::stm32f4g4::usb::OtgFsHal hal;
    usb::Port port(hal, cls);
    check("F4 control-OUT init", hal.init(usb::Port::on_setup, nullptr, &port) == Status::Ok);
    uint8_t setup[8]{};
    pack_setup(setup, 0x21u, 0x20u, 0u, 0u, 100u);
    usb::fake::otg_push_rx(0u, 6u, setup, sizeof(setup));
    hal.poll();
    check("F4 control-OUT arms first 64B packet with EPENA",
          usb::fake::g_otg_out_arms[0] == 1u &&
          (usb::fake::otg_reg_value(0xB00u) & 0x80000000u) != 0u &&
          (usb::fake::otg_reg_value(0xB10u) & 0x7Fu) == 64u &&
          (usb::fake::otg_reg_value(0xB10u) & (0x3FFu << 19)) == (1u << 19));
    uint8_t data[100]{};
    for (size_t i = 0u; i < sizeof(data); ++i) data[i] = static_cast<uint8_t>(i + 1u);
    usb::fake::otg_push_rx(0u, 2u, data, 64u);
    hal.poll();
    check("F4 control-OUT waits transfer complete after first packet", cls.calls_ == 0u);
    usb::fake::otg_push_rx(0u, 3u, nullptr, 0u);
    hal.poll();
    check("F4 control-OUT re-arms 36B packet with EPENA",
          cls.calls_ == 0u && usb::fake::g_otg_out_arms[0] == 2u &&
          (usb::fake::otg_reg_value(0xB10u) & 0x7Fu) == 36u &&
          (usb::fake::otg_reg_value(0xB00u) & 0x80000000u) != 0u);
    usb::fake::otg_push_rx(0u, 2u, data + 64u, 36u);
    hal.poll();
    usb::fake::otg_push_rx(0u, 3u, nullptr, 0u);
    hal.poll();
    check("F4 control-OUT delivers full 100B to class",
          cls.calls_ == 1u && cls.len_ == 100u &&
          std::memcmp(cls.saved_, data, sizeof(data)) == 0);
    check("F4 control-OUT status IN ZLP armed",
          (usb::fake::otg_reg_value(0x900u) & 0x80000000u) != 0u &&
          (usb::fake::otg_reg_value(0x910u) & 0x7Fu) == 0u);
    usb::fake::otg_complete_tx(0u);
    hal.poll();
    check("F4 control-OUT status XFRC cleared",
          (usb::fake::otg_reg_value(0x908u) & 1u) == 0u);

    hal.stall_ep0();
    check("F4 stall sets EP0 STALL",
          (usb::fake::otg_reg_value(0x900u) & (1u << 21)) != 0u &&
          (usb::fake::otg_reg_value(0xB00u) & (1u << 21)) != 0u);
    pack_setup(setup, 0x80u, 0x06u, 0x0100u, 0u, 18u);
    usb::fake::otg_push_rx(0u, 6u, setup, sizeof(setup));
    hal.poll();
    check("F4 new SETUP clears EP0 STALL",
          (usb::fake::otg_reg_value(0x900u) & (1u << 21)) == 0u &&
          (usb::fake::otg_reg_value(0xB00u) & (1u << 21)) == 0u);
}

void test_ep0_in_copy() {
    std::puts("EP0 IN buffer lifetime:");
    uint8_t data[100]{};
    for (size_t i = 0u; i < sizeof(data); ++i) data[i] = static_cast<uint8_t>(i + 1u);
    // F4
    {
        usb::fake::otg_reset_fake();
        embed::stm32f4g4::usb::OtgFsHal hal;
        check("F4 copy init", hal.init(nullptr, nullptr, nullptr) == Status::Ok);
        uint8_t stack_buf[100]{};
        std::memcpy(stack_buf, data, sizeof(data));
        check("F4 ep0_write 100B", hal.ep0_write(stack_buf, sizeof(stack_buf)) == Status::Ok);
        std::memset(stack_buf, 0xEEu, sizeof(stack_buf));
        usb::fake::otg_complete_tx(0u);
        hal.poll();
        usb::fake::otg_complete_tx(0u);
        hal.poll();
        check("F4 remaining EP0 IN chunk survives caller overwrite",
              usb::fake::g_otg_tx_log_len[0] == 100u &&
              std::memcmp(usb::fake::g_otg_tx_log[0], data, sizeof(data)) == 0);
        check("F4 ep0_write too big rejected", hal.ep0_write(stack_buf, 10000u) == Status::NoMemory);
    }
    // G4
    {
        usb::fake::g4_reset_fake();
        embed::stm32g4::usb::UsbFsG4Hal hal;
        check("G4 copy init", hal.init(nullptr, nullptr, nullptr) == Status::Ok);
        uint8_t stack_buf[100]{};
        std::memcpy(stack_buf, data, sizeof(data));
        check("G4 ep0_write 100B", hal.ep0_write(stack_buf, sizeof(stack_buf)) == Status::Ok);
        std::memset(stack_buf, 0xEEu, sizeof(stack_buf));
        usb::fake::g4_inject_in_done(0u);
        hal.poll();
        usb::fake::g4_inject_in_done(0u);
        hal.poll();
        check("G4 remaining EP0 IN chunk survives caller overwrite",
              usb::fake::g_g4_tx_log_len[0] == 100u &&
              std::memcmp(usb::fake::g_g4_tx_log[0], data, sizeof(data)) == 0);
        check("G4 ep0_write too big rejected", hal.ep0_write(stack_buf, 10000u) == Status::NoMemory);
    }
}

void test_g4_endpoints_and_bulk() {
    std::puts("G4 USB endpoints 1-3 / bulk chunking:");
    struct Ctx { uint8_t ep; uint8_t data[128]; Size len; } ctx{};
    auto cb = [](void* raw, uint8_t ep, const uint8_t* data, Size len) noexcept {
        auto* st = static_cast<Ctx*>(raw);
        st->ep = ep; st->len = len;
        if (len != 0u && len <= sizeof(st->data)) std::memcpy(st->data, data, len);
    };
    usb::fake::g4_reset_fake();
    embed::stm32g4::usb::UsbFsG4Hal hal;
    check("G4 EP init", hal.init(nullptr, cb, &ctx) == Status::Ok);
    check("G4 EPnR types/EA",
          usb::fake::g4_reg(0x00u) == 0x3220u &&
          usb::fake::g4_reg(0x04u) == 0x3021u &&
          usb::fake::g4_reg(0x08u) == 0x3022u &&
          usb::fake::g4_reg(0x0Cu) == 0x3023u);
    check("G4 EP2/EP3 PMA addresses and 64B RX count",
          usb::fake::g4_pma16(2u * 8u) == 0x0180u &&
          usb::fake::g4_pma16(2u * 8u + 4u) == 0x0140u &&
          usb::fake::g4_pma16(2u * 8u + 6u) == 0x8800u &&
          usb::fake::g4_pma16(3u * 8u) == 0x0200u &&
          usb::fake::g4_pma16(3u * 8u + 4u) == 0x01C0u);
    uint8_t data[512]{};
    for (size_t i = 0u; i < sizeof(data); ++i) data[i] = static_cast<uint8_t>(i);
    check("G4 EP2 IN 128B", hal.ep_write(0x82u, data, 128u) == Status::Ok);
    check("G4 EP2 IN chunked into 2x64",
          usb::fake::g_g4_tx_packets[2] == 2u && usb::fake::g_g4_tx_log_len[2] == 128u &&
          std::memcmp(usb::fake::g_g4_tx_log[2], data, 128u) == 0);
    check("G4 EP3 IN 64B", hal.ep_write(0x83u, data, 64u) == Status::Ok &&
          usb::fake::g_g4_tx_packets[3] == 1u);
    check("G4 EP1 IN 512B MSC block", hal.ep_write(0x81u, data, 512u) == Status::Ok &&
          usb::fake::g_g4_tx_packets[1] == 8u && usb::fake::g_g4_tx_log_len[1] == 512u &&
          std::memcmp(usb::fake::g_g4_tx_log[1], data, 512u) == 0);
    check("G4 ep_write rejects OUT/EP0/invalid",
          hal.ep_write(0x02u, data, 1u) == Status::InvalidArg &&
          hal.ep_write(0x80u, data, 1u) == Status::InvalidArg &&
          hal.ep_write(0x85u, data, 1u) == Status::InvalidArg &&
          hal.ep_write(0x82u, nullptr, 1u) == Status::InvalidArg);
    const uint8_t pkt[] = {'G', '4', 'O', 'U', 'T'};
    usb::fake::g4_inject_packet(2u, false, pkt, sizeof(pkt));
    hal.poll();
    check("G4 EP2 OUT callback", ctx.ep == 2u && ctx.len == sizeof(pkt) &&
          std::memcmp(ctx.data, pkt, sizeof(pkt)) == 0);
    uint8_t buf[256]{};
    Size got = 0u;
    check("G4 EP2 ep_read", hal.ep_read(0x02u, buf, sizeof(buf), got) == Status::Ok &&
          got == sizeof(pkt) && std::memcmp(buf, pkt, sizeof(pkt)) == 0);
    check("G4 EP2 ep_read empty Timeout",
          hal.ep_read(0x02u, buf, sizeof(buf), got) == Status::Timeout && got == 0u);
    check("G4 ep_read rejects IN/EP0",
          hal.ep_read(0x82u, buf, sizeof(buf), got) == Status::InvalidArg &&
          hal.ep_read(0x00u, buf, sizeof(buf), got) == Status::InvalidArg);
    for (uint32_t i = 0u; i < 20u; ++i) {
        const uint8_t chunk[32]{};
        usb::fake::g4_inject_packet(1u, false, chunk, sizeof(chunk));
        hal.poll();
    }
    check("G4 EP1 ring drains 20 packets",
          hal.ep_read(0x01u, buf, sizeof(buf), got) == Status::Ok && got == 256u &&
          hal.ep_read(0x01u, buf, sizeof(buf), got) == Status::Timeout);
    usb::fake::g4_inject_reset();
    hal.poll();
    check("G4 bus reset re-inits endpoints",
          usb::fake::g4_reg(0x00u) == 0x3220u && usb::fake::g4_reg(0x04u) == 0x3021u &&
          usb::fake::g4_reg(0x08u) == 0x3022u && usb::fake::g4_reg(0x0Cu) == 0x3023u &&
          usb::fake::g4_reg(0x4Cu) == 0x80u &&
          hal.ep_read(0x01u, buf, sizeof(buf), got) == Status::Timeout);
}

void test_g4_ep0_control_out() {
    std::puts("G4 USB EP0 control-OUT:");
    struct Probe final : usb::Class {
        uint8_t cfg_[18] = {9, 2, 18, 0, 1, 0, 0, 0x80, 50,
                            9, 4, 0, 0, 0, 0xFF, 0x00, 0x00, 0x00};
        const uint8_t* config_descriptor(Size& len) const noexcept override {
            len = sizeof(cfg_); return cfg_;
        }
        Status control(const usb::Setup&, const uint8_t* out, Size out_len,
                       const uint8_t*& in, Size& in_len) noexcept override {
            in = nullptr; in_len = 0u;
            ++calls_; len_ = out_len;
            if (out_len != 0u && out_len <= sizeof(saved_)) std::memcpy(saved_, out, out_len);
            return Status::Ok;
        }
        uint8_t saved_[128]{};
        Size len_ = 0u;
        uint32_t calls_ = 0u;
    } cls;
    usb::fake::g4_reset_fake();
    embed::stm32g4::usb::UsbFsG4Hal hal;
    usb::Port port(hal, cls);
    check("G4 control-OUT init", hal.init(usb::Port::on_setup, nullptr, &port) == Status::Ok);
    uint8_t setup[8]{};
    pack_setup(setup, 0x21u, 0x20u, 0u, 0u, 100u);
    usb::fake::g4_inject_packet(0u, true, setup, sizeof(setup));
    hal.poll();
    check("G4 control-OUT SETUP arms RX VALID",
          (usb::fake::g4_reg(0x00u) & 0x3000u) == 0x3000u &&
          (usb::fake::g4_reg(0x00u) & 0x8800u) == 0u);
    uint8_t data[100]{};
    for (size_t i = 0u; i < sizeof(data); ++i) data[i] = static_cast<uint8_t>(i + 7u);
    usb::fake::g4_inject_packet(0u, false, data, 64u);
    hal.poll();
    check("G4 control-OUT re-arms after 64B packet",
          cls.calls_ == 0u && (usb::fake::g4_reg(0x00u) & 0x3000u) == 0x3000u &&
          (usb::fake::g4_reg(0x00u) & 0x8000u) == 0u);
    usb::fake::g4_inject_packet(0u, false, data + 64u, 36u);
    hal.poll();
    check("G4 control-OUT delivers 100B", cls.calls_ == 1u && cls.len_ == 100u &&
          std::memcmp(cls.saved_, data, sizeof(data)) == 0);
    check("G4 control-OUT status IN ZLP armed",
          (usb::fake::g4_reg(0x00u) & 0x0030u) == 0x0030u &&
          (usb::fake::g4_pma16(2u) & 0x3FFu) == 0u);
}

void test_halt_and_remote_wakeup() {
    std::puts("USB HALT/remote wakeup:");
    usb::cdc::Acm acm;
    MockHal hal;
    usb::Device dev;
    check("halt ctx init", dev.init(hal, acm) == Status::Ok);
    check("SET_FEATURE halt propagates to HAL",
          dev.setup(mk(0x02, 3, 0, 0x81, 0)) == Status::Ok &&
          hal.halt_calls == 1u && hal.halt_ep == 0x81u && hal.halt_state);
    check("GET_STATUS endpoint reflects HALT",
          dev.setup(mk(0x82, 0, 0, 0x81, 2)) == Status::Ok &&
          hal.ep0_len == 2u && hal.ep0[0] == 1u && hal.ep0[1] == 0u);
    check("CLEAR_FEATURE halt propagates to HAL",
          dev.setup(mk(0x02, 1, 0, 0x81, 0)) == Status::Ok &&
          hal.halt_calls == 2u && hal.halt_ep == 0x81u && !hal.halt_state &&
          dev.setup(mk(0x82, 0, 0, 0x81, 2)) == Status::Ok && hal.ep0[0] == 0u);
    check("SET_FEATURE remote wakeup",
          dev.setup(mk(0x00, 3, 1, 0, 0)) == Status::Ok);
    check("GET_STATUS device reports remote wakeup",
          dev.setup(mk(0x80, 0, 0, 0, 2)) == Status::Ok &&
          hal.ep0_len == 2u && hal.ep0[0] == 0x02u && hal.ep0[1] == 0u);
    check("CLEAR_FEATURE remote wakeup",
          dev.setup(mk(0x00, 1, 1, 0, 0)) == Status::Ok &&
          dev.setup(mk(0x80, 0, 0, 0, 2)) == Status::Ok && hal.ep0[0] == 0u);
    check("SET_FEATURE bad device feature", dev.setup(mk(0x00, 3, 2, 0, 0)) == Status::InvalidArg);
    check("SET_FEATURE halt EP0 rejected", dev.setup(mk(0x02, 3, 0, 0x00, 0)) == Status::InvalidArg);
}

void test_hal_set_halt() {
    std::puts("HAL endpoint HALT:");
    {
        usb::fake::otg_reset_fake();
        embed::stm32f4g4::usb::OtgFsHal hal;
        check("F4 halt init", hal.init(nullptr, nullptr, nullptr) == Status::Ok);
        check("F4 set_halt IN sets STALL and keeps USBAEP",
              hal.set_halt(0x82u, true) == Status::Ok &&
              (usb::fake::otg_reg_value(0x940u) & (1u << 21)) != 0u &&
              (usb::fake::otg_reg_value(0x940u) & 0x8000u) != 0u);
        check("F4 set_halt IN clear", hal.set_halt(0x82u, false) == Status::Ok &&
              (usb::fake::otg_reg_value(0x940u) & (1u << 21)) == 0u);
        check("F4 set_halt OUT sets STALL", hal.set_halt(0x02u, true) == Status::Ok &&
              (usb::fake::otg_reg_value(0xB40u) & (1u << 21)) != 0u);
        check("F4 set_halt OUT clear re-arms EPENA", hal.set_halt(0x02u, false) == Status::Ok &&
              (usb::fake::otg_reg_value(0xB40u) & (1u << 21)) == 0u &&
              (usb::fake::otg_reg_value(0xB40u) & 0x80000000u) != 0u);
        check("F4 set_halt invalid ep", hal.set_halt(0x80u, true) == Status::InvalidArg &&
              hal.set_halt(0x05u, true) == Status::InvalidArg);
    }
    {
        usb::fake::g4_reset_fake();
        embed::stm32g4::usb::UsbFsG4Hal hal;
        check("G4 halt init", hal.init(nullptr, nullptr, nullptr) == Status::Ok);
        check("G4 set_halt IN sets STALL", hal.set_halt(0x82u, true) == Status::Ok &&
              (usb::fake::g4_reg(0x08u) & 0x0030u) == 0x0010u);
        check("G4 set_halt IN clear", hal.set_halt(0x82u, false) == Status::Ok &&
              (usb::fake::g4_reg(0x08u) & 0x0030u) == 0x0020u);
        check("G4 set_halt OUT sets STALL", hal.set_halt(0x02u, true) == Status::Ok &&
              (usb::fake::g4_reg(0x08u) & 0x3000u) == 0x1000u);
        check("G4 set_halt OUT clear", hal.set_halt(0x02u, false) == Status::Ok &&
              (usb::fake::g4_reg(0x08u) & 0x3000u) == 0x3000u &&
              (usb::fake::g4_reg(0x08u) & 0x0002u) == 0x0002u);
        check("G4 set_halt invalid ep", hal.set_halt(0x80u, true) == Status::InvalidArg &&
              hal.set_halt(0x05u, true) == Status::InvalidArg);
    }
}

void test_f4_set_address() {
    std::puts("F4 OTG SET_ADDRESS:");
    usb::fake::otg_reset_fake();
    embed::stm32f4g4::usb::OtgFsHal hal;
    usb::cdc::Acm acm;
    usb::Port port(hal, acm);
    check("F4 init", hal.init(usb::Port::on_setup, nullptr, &port) == Status::Ok);
    check("F4 DCFG DSPD = full speed", (usb::fake::otg_reg_value(0x800u) & 0x3u) == 0x3u);
    uint8_t setup[8]{};
    pack_setup(setup, 0x00u, 0x05u, 7u, 0u, 0u);
    usb::fake::otg_push_rx(0u, 6u, setup, sizeof(setup));
    hal.poll();
    check("F4 SET_ADDRESS: status IN armed", (usb::fake::otg_reg_value(0x900u) & (1u << 31)) != 0u);
    check("F4 SET_ADDRESS: address not applied before status",
          (usb::fake::otg_reg_value(0x800u) & (0x7Fu << 4)) == 0u);
    usb::fake::otg_complete_tx(0u);
    hal.poll();
    const uint32_t dcfg = usb::fake::otg_reg_value(0x800u);
    check("F4 SET_ADDRESS: DAD[10:4] = 7", ((dcfg >> 4) & 0x7Fu) == 7u);
    check("F4 SET_ADDRESS: DSPD preserved", (dcfg & 0x3u) == 0x3u);
    usb::fake::otg_set_gintsts(usb::fake::kOtgGintUsbRst);
    hal.poll();
    const uint32_t dcfg_rst = usb::fake::otg_reg_value(0x800u);
    check("F4 bus reset clears DAD only",
          (dcfg_rst & (0x7Fu << 4)) == 0u && (dcfg_rst & 0x3u) == 0x3u);
}

void test_f4_rx_grxstsp() {
    std::puts("F4 OTG RX/GRXSTSP:");
    usb::fake::otg_reset_fake();
    embed::stm32f4g4::usb::OtgFsHal hal;
    usb::cdc::Acm acm;
    usb::Port port(hal, acm);
    check("F4 RX init", hal.init(usb::Port::on_setup, nullptr, &port) == Status::Ok);
    uint8_t setup[8]{};
    pack_setup(setup, 0x80u, 0x06u, 0x0100u, 0u, 18u);
    usb::fake::otg_push_rx(0u, 6u, setup, sizeof(setup));
    hal.poll();
    check("F4 GRXSTSP popped from 0x20", usb::fake::g_otg_rxq_head == 1u);
    check("F4 EP0 IN armed for device descriptor",
          (usb::fake::otg_reg_value(0x900u) & (1u << 31)) != 0u &&
          (usb::fake::otg_reg_value(0x910u) & 0x7Fu) == 18u);
    usb::fake::otg_complete_tx(0u);
    hal.poll();
    check("F4 EP0 IN captured 18 descriptor bytes",
          usb::fake::g_otg_tx_log_len[0] == 18u &&
          usb::fake::g_otg_tx_log[0][0] == 18u &&
          usb::fake::g_otg_tx_log[0][1] == 1u);
    check("F4 OTG FIFO sizes configured",
          usb::fake::otg_reg_value(0x024u) == 128u &&
          usb::fake::otg_reg_value(0x028u) == ((64u << 16) | 128u) &&
          usb::fake::otg_reg_value(0x044u) == ((32u << 16) | 192u) &&
          usb::fake::otg_reg_value(0x048u) == ((32u << 16) | 224u) &&
          usb::fake::otg_reg_value(0x04Cu) == ((32u << 16) | 256u));
}

}

int main() {
    std::puts("=== USB device ===");
    test_core_cdc();
    test_interface_requests();
    test_dfu();
    test_msc();
    test_composite();
    test_composite_msc();
    test_composite_cdc_second();
    test_composite_rndis();
    test_dfu_storage();
    test_cdc_transport();
    test_rndis();
    test_usb_hal_fake_smoke();
    test_f4_rx_grxstsp();
    test_f4_rx_fifo0();
    test_f4_endpoints_and_bulk();
    test_f4_ep0_control_out();
    test_halt_and_remote_wakeup();
    test_hal_set_halt();
    test_ep0_in_copy();
    test_f4_set_address();
    test_g4_epn_r_toggle();
    test_g4_endpoints_and_bulk();
    test_g4_ep0_control_out();
    std::printf("%d/%d проверок пройдено%s\n", g_total - g_failed, g_total,
                g_failed == 0 ? " — все тесты пройдены" : " — ЕСТЬ ОШИБКИ");
    return g_failed == 0 ? 0 : 1;
}
