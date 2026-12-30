#include "os/net/dhcp.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (data == nullptr || size == 0u || size > 1024u) return 0;
    using embed::Size;
    using embed::net::DhcpClient;
    using embed::net::DhcpLease;
    const Size n = static_cast<Size>(size);
    const uint8_t mac[6] = {0x02u, 0x4Du, 0x43u, 0x00u, 0x00u, 0x03u};
    const uint32_t xid = 0x12345678u;
    uint8_t type = 0u;
    DhcpLease lease{};
    (void)DhcpClient::parse_reply(data, n, xid, mac, type, lease);

    uint8_t pkt[1024]{};
    pkt[0] = 2u;
    pkt[1] = 1u;
    pkt[2] = 6u;
    pkt[4] = static_cast<uint8_t>(xid);
    pkt[5] = static_cast<uint8_t>(xid >> 8u);
    pkt[6] = static_cast<uint8_t>(xid >> 16u);
    pkt[7] = static_cast<uint8_t>(xid >> 24u);
    for (uint8_t i = 0u; i < 6u; ++i) pkt[28u + i] = mac[i];
    pkt[236] = 0x63u;
    pkt[237] = 0x82u;
    pkt[238] = 0x53u;
    pkt[239] = 0x63u;
    pkt[240] = 53u;
    pkt[241] = 1u;
    const uint8_t first = (n > 0u) ? data[0] : 0u;
    const uint8_t kind = static_cast<uint8_t>(first % 3u);
    pkt[242] = (kind == 0u) ? 2u : ((kind == 1u) ? 5u : 7u);
    Size opt = n;
    if (opt > sizeof(pkt) - 243u) opt = static_cast<Size>(sizeof(pkt) - 243u);
    if (opt > 0u) std::memcpy(pkt + 243u, data, opt);
    (void)DhcpClient::parse_reply(pkt, 243u + opt, xid, mac, type, lease);
    return 0;
}
