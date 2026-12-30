#include "os/net/dns.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (data == nullptr || size == 0u || size > 512u) return 0;
    using embed::Size;
    using embed::net::DnsClient;
    const Size n = static_cast<Size>(size);
    uint8_t ip[4]{};

    const uint16_t xid = (n >= 2u)
        ? static_cast<uint16_t>((data[0] << 8u) | data[1])
        : 0u;
    (void)DnsClient::parse_answer(data, n, "example.com", xid, ip);

    uint8_t pkt[12u + 17u + 512u]{};
    pkt[0] = 0x12u;
    pkt[1] = 0x34u;
    pkt[2] = 0x81u;
    pkt[3] = 0x80u;
    pkt[4] = 0x00u;
    pkt[5] = 0x01u;
    pkt[6] = 0x00u;
    pkt[7] = static_cast<uint8_t>(1u + (data[0] & 0x0Fu));
    static const uint8_t kQuestion[17] = {
        7u, 'e', 'x', 'a', 'm', 'p', 'l', 'e',
        3u, 'c', 'o', 'm', 0u, 0u, 1u, 0u, 1u
    };
    std::memcpy(pkt + 12u, kQuestion, sizeof(kQuestion));
    std::memcpy(pkt + 12u + sizeof(kQuestion), data, n);
    (void)DnsClient::parse_answer(
        pkt, static_cast<Size>(12u + sizeof(kQuestion) + n),
        "example.com", 0x1234u, ip);
    return 0;
}
