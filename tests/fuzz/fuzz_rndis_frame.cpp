#include "os/net/rndis_factory.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {

using embed::Size;
using embed::Status;

class FakeHal final : public embed::usb::Hal {
public:
    Status ep0_write(const void*, Size) noexcept override { return Status::Ok; }
    Status ep0_read(void*, Size, Size& got) noexcept override {
        got = 0u;
        return Status::Unavailable;
    }
    Status ep_write(uint8_t, const void*, Size) noexcept override { return Status::Ok; }
    Status ep_read(uint8_t, void*, Size, Size& got) noexcept override {
        got = 0u;
        return Status::Unavailable;
    }
    void stall_ep0() noexcept override {}
};

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (data == nullptr || size > 1024u) return 0;
    const Size n = static_cast<Size>(size);

    embed::usb::rndis::Rndis rndis;
    FakeHal hal;
    embed::net::RndisFactory factory(rndis, hal);
    (void)factory.init();

    embed::net::Socket* udp_sock = nullptr;
    if (factory.create(embed::net::Protocol::Udp, udp_sock) == Status::Ok &&
        udp_sock != nullptr) {
        (void)static_cast<embed::net::RndisSocket*>(udp_sock)->begin(
            &factory, embed::net::Protocol::Udp, 68u);
    }
    embed::net::Socket* tcp_sock = nullptr;
    if (factory.create(embed::net::Protocol::Tcp, tcp_sock) == Status::Ok &&
        tcp_sock != nullptr) {
        (void)static_cast<embed::net::RndisSocket*>(tcp_sock)->begin(
            &factory, embed::net::Protocol::Tcp, 80u);
    }

    if (n >= 44u) (void)rndis.receive(data, n);
    if (n >= 14u) embed::net::RndisFactory::frame_sink(&factory, data, n);

    if (n <= 1024u) {
        uint8_t frame[14u + 20u + 8u + 1024u]{};
        frame[0] = 0x02u; frame[1] = 0x4Du; frame[2] = 0x43u;
        frame[3] = 0x00u; frame[4] = 0x00u; frame[5] = 0x01u;
        frame[6] = 0x02u; frame[7] = 0x4Du; frame[8] = 0x43u;
        frame[9] = 0x00u; frame[10] = 0x00u; frame[11] = 0x02u;
        frame[12] = 0x08u;
        frame[13] = 0x00u;
        uint8_t* ip = frame + 14u;
        ip[0] = 0x45u;
        const Size total = 20u + 8u + n;
        ip[2] = static_cast<uint8_t>(total >> 8u);
        ip[3] = static_cast<uint8_t>(total);
        ip[8] = 64u;
        ip[9] = 17u;
        ip[12] = 192u; ip[13] = 168u; ip[14] = 137u; ip[15] = 1u;
        ip[16] = 192u; ip[17] = 168u; ip[18] = 137u; ip[19] = 2u;
        uint8_t* udp = ip + 20u;
        udp[0] = 0x04u;
        udp[1] = 0xD2u;
        udp[2] = 0x00u;
        udp[3] = 68u;
        const Size ulen = 8u + n;
        udp[4] = static_cast<uint8_t>(ulen >> 8u);
        udp[5] = static_cast<uint8_t>(ulen);
        if (n > 0u) std::memcpy(udp + 8u, data, n);
        embed::net::RndisFactory::frame_sink(&factory, frame, 14u + total);
    }
    return 0;
}
