#include "dhcp.hpp"

namespace embed::net {
namespace {
uint32_t g_xid_state = 0x4D434631u;

uint32_t next_xid() noexcept {
    uint32_t seed = 0x9E3779B9u;
    if (config::OsTimer::TimeAvailable()) {
        seed ^= static_cast<uint32_t>(config::OsTimer::NowMs());
    }
    Lock lock;
    uint32_t x = g_xid_state;
    x ^= x << 13u;
    x ^= x >> 17u;
    x ^= x << 5u;
    g_xid_state = x;
    uint32_t v = x ^ seed;
    v ^= v >> 16u;
    v *= 0x7FEB352Du;
    v ^= v >> 15u;
    v *= 0x846CA68Bu;
    v ^= v >> 16u;
    return (v == 0u) ? 1u : v;
}
} // namespace

uint32_t DhcpClient::rd32be(const uint8_t* p) noexcept {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}
uint32_t DhcpClient::rd32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}
void DhcpClient::put32(uint8_t* p, uint32_t v) noexcept {
    p[0] = static_cast<uint8_t>(v); p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16); p[3] = static_cast<uint8_t>(v >> 24);
}

bool DhcpClient::same_ip(const uint8_t a[4], const uint8_t b[4]) noexcept {
    for (uint8_t i = 0u; i < 4u; ++i) {
        if (a[i] != b[i]) return false;
    }
    return true;
}

bool DhcpClient::ip_zero(const uint8_t ip[4]) noexcept {
    return ip[0] == 0u && ip[1] == 0u && ip[2] == 0u && ip[3] == 0u;
}

Size DhcpClient::build_discover(uint8_t* out, Size cap, uint32_t xid,
                                const uint8_t mac[6]) noexcept {
    return build(out, cap, xid, mac, 1u, nullptr, false);
}
Size DhcpClient::build_request(uint8_t* out, Size cap, uint32_t xid,
                               const uint8_t mac[6], const DhcpLease& lease) noexcept {
    return build(out, cap, xid, mac, 3u, &lease, false);
}
Size DhcpClient::build_renew(uint8_t* out, Size cap, uint32_t xid,
                             const uint8_t mac[6], const DhcpLease& lease) noexcept {
    return build(out, cap, xid, mac, 3u, &lease, true);
}

Size DhcpClient::build(uint8_t* out, Size cap, uint32_t xid, const uint8_t mac[6],
                       uint8_t type, const DhcpLease* lease, bool renew) noexcept {
    if (out == nullptr || cap < 280u || mac == nullptr) return 0u;
    for (Size i = 0u; i < 240u; ++i) out[i] = 0u;
    out[0] = 1u; out[1] = 1u; out[2] = 6u;
    put32(out + 4u, xid);
    out[10] = 0x80u; out[11] = 0x00u;
    for (uint8_t i = 0u; i < 6u; ++i) out[28u + i] = mac[i];
    if (renew && lease != nullptr) {
        for (uint8_t i = 0u; i < 4u; ++i) out[12u + i] = lease->ip[i];
    }
    put32(out + 236u, 0x63825363u);
    Size n = 240u;
    out[n++] = 53u; out[n++] = 1u; out[n++] = type;
    if (lease != nullptr) {
        if (!renew) {
            out[n++] = 50u; out[n++] = 4u;
            for (uint8_t i = 0u; i < 4u; ++i) out[n++] = lease->ip[i];
            out[n++] = 54u; out[n++] = 4u;
            for (uint8_t i = 0u; i < 4u; ++i) out[n++] = lease->server[i];
        }
        out[n++] = 57u; out[n++] = 2u;
        out[n++] = 0x05u; out[n++] = 0xDCu;             // max message size 1500
        out[n++] = 61u; out[n++] = 7u; out[n++] = 1u;
        for (uint8_t i = 0u; i < 6u; ++i) out[n++] = mac[i];
    }
    out[n++] = 55u; out[n++] = 4u;
    out[n++] = 1u; out[n++] = 3u; out[n++] = 6u; out[n++] = 51u;
    out[n++] = 255u;
    return n;
}

bool DhcpClient::parse_reply(const uint8_t* pkt, Size len, uint32_t xid,
                             const uint8_t mac[6], uint8_t& type,
                             DhcpLease& lease) noexcept {
    type = 0u;
    if (pkt == nullptr || mac == nullptr || len < 240u) return false;
    if (pkt[0] != 2u || pkt[1] != 1u || pkt[2] != 6u) return false;
    if (rd32(pkt + 4u) != xid) return false;
    for (uint8_t i = 0u; i < 6u; ++i) {
        if (pkt[28u + i] != mac[i]) return false;
    }
    if (rd32be(pkt + 236u) != 0x63825363u) return false;

    DhcpLease parsed{};
    for (uint8_t i = 0u; i < 4u; ++i) parsed.ip[i] = pkt[16u + i];
    Size pos = 240u;
    bool have_type = false;
    while (pos < len) {
        const uint8_t code = pkt[pos++];
        if (code == 0u) continue;
        if (code == 255u) break;
        if (pos >= len) return false;
        const uint8_t olen = pkt[pos++];
        if (pos + olen > len) return false;
        if (code == 53u && olen >= 1u) {
            type = pkt[pos]; have_type = true;
        } else if (code == 1u && olen >= 4u) {
            for (uint8_t i = 0u; i < 4u; ++i) parsed.mask[i] = pkt[pos + i];
        } else if (code == 3u && olen >= 4u) {
            for (uint8_t i = 0u; i < 4u; ++i) parsed.gw[i] = pkt[pos + i];
        } else if (code == 6u && olen >= 4u) {
            for (uint8_t i = 0u; i < 4u; ++i) parsed.dns[i] = pkt[pos + i];
        } else if (code == 54u && olen >= 4u) {
            for (uint8_t i = 0u; i < 4u; ++i) parsed.server[i] = pkt[pos + i];
        } else if (code == 51u && olen >= 4u) {
            parsed.lease_s = rd32be(pkt + pos);
        } else if (code == 58u && olen >= 4u) {
            parsed.t1_s = rd32be(pkt + pos);
        } else if (code == 59u && olen >= 4u) {
            parsed.t2_s = rd32be(pkt + pos);
        }
        pos = static_cast<Size>(pos + olen);
    }
    if (!have_type || (type != 2u && type != 5u && type != 7u)) return false;
    lease = parsed;
    return true;
}

Status DhcpClient::acquire(Socket& sock, const uint8_t mac[6], DhcpLease& lease,
                           uint32_t timeout_ms) noexcept {
    if (mac == nullptr) return Status::InvalidArg;
    lease = DhcpLease{};
    const uint32_t xid = next_xid();
    uint8_t pkt[300]{};
    const Size n = build_discover(pkt, sizeof(pkt), xid, mac);
    if (n == 0u) return Status::InvalidArg;
    const Endpoint bcast{255, 255, 255, 255, 67u};
    Size sent = 0u;
    Status st = sock.send_to(bcast, pkt, n, sent);
    if (st != Status::Ok) return st;

    constexpr uint32_t kRetryMs = 500u;
    const bool timed = config::OsTimer::TimeAvailable();
    const uint64_t start = timed ? config::OsTimer::NowMs() : 0u;
    uint64_t nominal = 0u;
    uint64_t last_send = 0u;
    DhcpLease offer{};
    bool got_offer = false;
    for (uint16_t attempt = 0u; attempt < 64u; ++attempt) {
        const uint64_t now = timed ? config::OsTimer::NowMs() - start : nominal;
        if (now >= timeout_ms) break;
        uint64_t since_send = now - last_send;
        if (since_send >= kRetryMs) {
            st = sock.send_to(bcast, pkt, n, sent);
            if (st != Status::Ok) return st;
            last_send = now;
            since_send = 0u;
        }
        uint64_t wait = kRetryMs - since_send;
        const uint64_t left = timeout_ms - now;
        if (left < wait) wait = left;
        Endpoint from{};
        uint8_t rx[512]{};
        Size got = 0u;
        st = sock.recv_from(from, rx, sizeof(rx), got, static_cast<uint32_t>(wait));
        if (st == Status::Timeout) {
            if (!timed) nominal += wait;
            continue;
        }
        if (st != Status::Ok) return st;
        uint8_t type = 0u;
        DhcpLease candidate{};
        if (!parse_reply(rx, got, xid, mac, type, candidate)) continue;
        if (type == 7u) return Status::Aborted;
        if (type != 2u) continue;
        if (ip_zero(candidate.ip) || ip_zero(candidate.server)) continue;
        offer = candidate;
        got_offer = true;
        break;
    }
    if (!got_offer) return Status::Timeout;

    uint8_t reqpkt[300]{};
    const Size rn = build_request(reqpkt, sizeof(reqpkt), xid, mac, offer);
    if (rn == 0u) return Status::InvalidArg;
    st = sock.send_to(bcast, reqpkt, rn, sent);
    if (st != Status::Ok) return st;

    const uint64_t ack_start = timed ? config::OsTimer::NowMs() : 0u;
    uint64_t ack_nominal = 0u;
    uint64_t req_last_send = 0u;
    for (uint16_t attempt = 0u; attempt < 64u; ++attempt) {
        const uint64_t now = timed ? config::OsTimer::NowMs() - ack_start : ack_nominal;
        if (now >= timeout_ms) break;
        uint64_t since_send = now - req_last_send;
        if (since_send >= kRetryMs) {
            st = sock.send_to(bcast, reqpkt, rn, sent);
            if (st != Status::Ok) return st;
            req_last_send = now;
            since_send = 0u;
        }
        uint64_t wait = kRetryMs - since_send;
        const uint64_t left = timeout_ms - now;
        if (left < wait) wait = left;
        Endpoint from{};
        uint8_t rx[512]{};
        Size got = 0u;
        st = sock.recv_from(from, rx, sizeof(rx), got, static_cast<uint32_t>(wait));
        if (st == Status::Timeout) {
            if (!timed) ack_nominal += wait;
            continue;
        }
        if (st != Status::Ok) return st;
        uint8_t type = 0u;
        DhcpLease candidate{};
        if (!parse_reply(rx, got, xid, mac, type, candidate)) continue;
        if (type == 7u) {
            if (ip_zero(candidate.server) || same_ip(candidate.server, offer.server)) {
                return Status::Aborted;
            }
            continue;
        }
        if (type != 5u) continue;
        if (ip_zero(candidate.server) || !same_ip(candidate.server, offer.server)) continue;
        if (!same_ip(candidate.ip, offer.ip)) continue;
        lease = candidate;
        lease.obtained_ms = timed ? config::OsTimer::NowMs() : 0u;
        return Status::Ok;
    }
    return Status::Timeout;
}

Status DhcpClient::renew(Socket& sock, const uint8_t mac[6], DhcpLease& lease,
                         uint32_t timeout_ms) noexcept {
    if (mac == nullptr) return Status::InvalidArg;
    const DhcpLease old = lease;
    const uint32_t xid = next_xid();
    uint8_t pkt[300]{};
    const Size n = build_renew(pkt, sizeof(pkt), xid, mac, old);
    if (n == 0u) return Status::InvalidArg;
    const Endpoint bcast{255, 255, 255, 255, 67u};
    Size sent = 0u;
    Status st = sock.send_to(bcast, pkt, n, sent);
    if (st != Status::Ok) return st;

    constexpr uint32_t kRetryMs = 500u;
    const bool timed = config::OsTimer::TimeAvailable();
    const uint64_t start = timed ? config::OsTimer::NowMs() : 0u;
    uint64_t nominal = 0u;
    uint64_t last_send = 0u;
    for (uint16_t attempt = 0u; attempt < 64u; ++attempt) {
        const uint64_t now = timed ? config::OsTimer::NowMs() - start : nominal;
        if (now >= timeout_ms) break;
        uint64_t since_send = now - last_send;
        if (since_send >= kRetryMs) {
            st = sock.send_to(bcast, pkt, n, sent);
            if (st != Status::Ok) return st;
            last_send = now;
            since_send = 0u;
        }
        uint64_t wait = kRetryMs - since_send;
        const uint64_t left = timeout_ms - now;
        if (left < wait) wait = left;
        Endpoint from{};
        uint8_t rx[512]{};
        Size got = 0u;
        st = sock.recv_from(from, rx, sizeof(rx), got, static_cast<uint32_t>(wait));
        if (st == Status::Timeout) {
            if (!timed) nominal += wait;
            continue;
        }
        if (st != Status::Ok) return st;
        uint8_t type = 0u;
        DhcpLease candidate{};
        if (!parse_reply(rx, got, xid, mac, type, candidate)) continue;
        if (type == 7u) {
            if (ip_zero(old.server) || ip_zero(candidate.server) ||
                same_ip(candidate.server, old.server)) {
                return Status::Aborted;
            }
            continue;
        }
        if (type != 5u) continue;
        if (ip_zero(candidate.server)) continue;
        if (!ip_zero(old.server) && !same_ip(candidate.server, old.server)) continue;
        if (!same_ip(candidate.ip, old.ip)) continue;
        lease = candidate;
        lease.obtained_ms = timed ? config::OsTimer::NowMs() : 0u;
        return Status::Ok;
    }
    return Status::Timeout;
}

} // namespace embed::net
