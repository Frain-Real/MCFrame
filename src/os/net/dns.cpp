#include "dns.hpp"
#include "../config/time_config.hpp"

namespace embed::net {
namespace {

uint32_t g_xid_state = 0x6D2B79F5u;

uint16_t next_xid() noexcept {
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
    return static_cast<uint16_t>(v ^ (v >> 16u));
}

char ascii_lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

/// Разобрать имя (с поддержкой сжатия) и проверить, что оно совпадает с host.
bool read_name_matches(const uint8_t* pkt, Size len, Size& pos, const char* host,
                       bool& matches) noexcept {
    Size host_pos = 0u;
    Size p = pos;
    Size after = pos;
    bool jumped = false;
    bool equal = true;
    uint8_t jumps = 0u;
    for (;;) {
        if (p >= len) return false;
        const uint8_t b = pkt[p++];
        if (b == 0u) {
            if (!jumped) after = p;
            break;
        }
        if ((b & 0xC0u) == 0xC0u) {
            if (p >= len) return false;
            const uint16_t off = static_cast<uint16_t>(((b & 0x3Fu) << 8u) | pkt[p]);
            if (!jumped) {
                after = p + 1u;
                jumped = true;
            }
            if (off >= len || ++jumps > 32u) return false;
            p = off;
            continue;
        }
        if ((b & 0xC0u) != 0u || b > 63u || p + b > len) return false;
        if (equal) {
            if (host[host_pos] == '\0') {
                equal = false;
            } else {
                const Size start = host_pos;
                while (host[host_pos] != '\0' && host[host_pos] != '.') ++host_pos;
                if (host_pos - start != b) {
                    equal = false;
                } else {
                    for (Size i = 0u; i < b; ++i) {
                        if (ascii_lower(static_cast<char>(pkt[p + i])) !=
                            ascii_lower(host[start + i])) {
                            equal = false;
                            break;
                        }
                    }
                }
                if (equal && host[host_pos] == '.') {
                    ++host_pos;
                    if (host[host_pos] == '\0') equal = false;
                }
            }
        }
        p = static_cast<Size>(p + b);
    }
    pos = after;
    matches = equal && host[host_pos] == '\0';
    return true;
}

/// Развернуть имя (с поддержкой сжатия) в строку в нижнем регистре.
bool read_name_to_string(const uint8_t* pkt, Size len, Size pos, char* out,
                         Size cap) noexcept {
    Size out_len = 0u;
    Size p = pos;
    uint8_t jumps = 0u;
    bool first = true;
    for (;;) {
        if (p >= len) return false;
        const uint8_t b = pkt[p++];
        if (b == 0u) break;
        if ((b & 0xC0u) == 0xC0u) {
            if (p >= len) return false;
            const uint16_t off = static_cast<uint16_t>(((b & 0x3Fu) << 8u) | pkt[p]);
            if (off >= len || ++jumps > 32u) return false;
            p = off;
            continue;
        }
        if ((b & 0xC0u) != 0u || b > 63u || p + b > len) return false;
        if (!first) {
            if (out_len + 1u >= cap) return false;
            out[out_len++] = '.';
        }
        first = false;
        if (out_len + b >= cap) return false;
        for (Size i = 0u; i < b; ++i) {
            out[out_len++] = ascii_lower(static_cast<char>(pkt[p + i]));
        }
        p = static_cast<Size>(p + b);
    }
    if (out_len >= cap) return false;
    out[out_len] = '\0';
    return true;
}

} // namespace

Size DnsClient::build_query(uint8_t* out, Size cap, const char* host,
                            uint16_t xid) noexcept {
    if (out == nullptr || cap < 18u || host == nullptr || host[0] == '\0') return 0u;
    for (Size i = 0u; i < 12u; ++i) out[i] = 0u;
    out[0] = static_cast<uint8_t>(xid >> 8u);
    out[1] = static_cast<uint8_t>(xid);
    out[2] = 0x01u; out[3] = 0x00u;
    out[5] = 0x01u;
    Size n = 12u;
    Size label = 0u;
    for (const char* p = host;; ++p) {
        if (*p == '.' || *p == '\0') {
            if (label == 0u || label > 63u || n + 1u + label + 5u > cap) return 0u;
            out[n++] = static_cast<uint8_t>(label);
            for (Size i = 0u; i < label; ++i) out[n++] = static_cast<uint8_t>(p[i - label]);
            label = 0u;
            if (*p == '\0') break;
        } else {
            ++label;
            if (label > 63u) return 0u;
        }
    }
    out[n++] = 0u;
    out[n++] = 0x00u; out[n++] = 0x01u;
    out[n++] = 0x00u; out[n++] = 0x01u;
    return n;
}

bool DnsClient::skip_name(const uint8_t* pkt, Size len, Size& pos) noexcept {
    for (uint8_t guard = 0u; guard < 64u; ++guard) {
        if (pos >= len) return false;
        const uint8_t b = pkt[pos++];
        if (b == 0u) return true;
        if ((b & 0xC0u) == 0xC0u) {
            if (pos >= len) return false;
            ++pos;
            return true;
        }
        if ((b & 0xC0u) != 0u || pos + b > len) return false;
        pos = static_cast<Size>(pos + b);
    }
    return false;
}

bool DnsClient::question_matches(const uint8_t* pkt, Size len, Size& pos,
                                 const char* host) noexcept {
    Size h = 0u;
    for (uint8_t guard = 0u; guard < 128u; ++guard) {
        if (pos >= len) return false;
        const uint8_t b = pkt[pos++];
        if (b == 0u) return host[h] == '\0';
        if (b > 63u || (b & 0xC0u) != 0u || pos + b > len) return false;
        const Size start = h;
        while (host[h] != '\0' && host[h] != '.') ++h;
        if (h - start != b) return false;
        for (Size i = 0u; i < b; ++i) {
            if (ascii_lower(static_cast<char>(pkt[pos + i])) !=
                ascii_lower(host[start + i])) {
                return false;
            }
        }
        pos = static_cast<Size>(pos + b);
        if (host[h] == '.') {
            ++h;
            if (host[h] == '\0') return false;
        }
    }
    return false;
}

bool DnsClient::parse_answer(const uint8_t* pkt, Size len, const char* host,
                             uint16_t xid, uint8_t ip[4]) noexcept {
    if (pkt == nullptr || len < 12u || host == nullptr || ip == nullptr) return false;
    if (static_cast<uint16_t>((pkt[0] << 8) | pkt[1]) != xid) return false;
    const uint16_t flags = static_cast<uint16_t>((pkt[2] << 8) | pkt[3]);
    if ((flags & 0x8000u) == 0u) return false;          // QR: это ответ
    if ((flags & 0x7800u) != 0u) return false;          // opcode = QUERY
    if ((flags & 0x0200u) != 0u) return false;          // TC: ответ обрезан
    if ((flags & 0x000Fu) != 0u) return false;          // RCODE = NOERROR
    const uint16_t qd = static_cast<uint16_t>((pkt[4] << 8) | pkt[5]);
    const uint16_t an = static_cast<uint16_t>((pkt[6] << 8) | pkt[7]);
    if (qd != 1u || an == 0u) return false;
    Size pos = 12u;
    if (!question_matches(pkt, len, pos, host)) return false;
    if (pos + 4u > len) return false;
    const uint16_t qtype = static_cast<uint16_t>((pkt[pos] << 8) | pkt[pos + 1u]);
    const uint16_t qclass = static_cast<uint16_t>((pkt[pos + 2u] << 8) | pkt[pos + 3u]);
    if (qtype != 1u || qclass != 1u) return false;
    pos += 4u;
    const Size first_answer = pos;

    // CNAME может переименовать запрошенное имя; помним текущее имя цепочки
    // и принимаем A только с owner-name из этой цепочки.
    static constexpr Size kNameCap = 256u;
    static constexpr uint8_t kMaxCnameChain = 8u;
    char current[kNameCap]{};
    Size hlen = 0u;
    while (host[hlen] != '\0') {
        if (hlen + 1u >= kNameCap) return false;
        current[hlen] = ascii_lower(host[hlen]);
        ++hlen;
    }
    current[hlen] = '\0';

    for (uint8_t depth = 0u; depth <= kMaxCnameChain; ++depth) {
        bool have_a = false;
        uint8_t aip[4]{};
        bool have_cname = false;
        char next[kNameCap]{};
        Size p = first_answer;
        for (uint16_t i = 0u; i < an; ++i) {
            bool owner_ok = false;
            if (!read_name_matches(pkt, len, p, current, owner_ok) || p + 10u > len) {
                return false;
            }
            const uint16_t type = static_cast<uint16_t>((pkt[p] << 8) | pkt[p + 1u]);
            const uint16_t clazz = static_cast<uint16_t>((pkt[p + 2u] << 8) | pkt[p + 3u]);
            const uint16_t rdlen = static_cast<uint16_t>((pkt[p + 8u] << 8) | pkt[p + 9u]);
            p += 10u;
            if (p + rdlen > len) return false;
            if (owner_ok && clazz == 1u) {
                if (type == 1u && rdlen == 4u && !have_a) {
                    for (uint8_t k = 0u; k < 4u; ++k) aip[k] = pkt[p + k];
                    have_a = true;
                } else if (type == 5u && !have_cname) {
                    if (!read_name_to_string(pkt, len, p, next, kNameCap)) return false;
                    have_cname = true;
                }
            }
            p = static_cast<Size>(p + rdlen);
        }
        if (have_a) {
            for (uint8_t k = 0u; k < 4u; ++k) ip[k] = aip[k];
            return true;
        }
        if (!have_cname) return false;
        bool same = true;
        for (Size i = 0u;; ++i) {
            if (next[i] != current[i]) {
                same = false;
                break;
            }
            if (next[i] == '\0') break;
        }
        if (same) return false;  // петля CNAME
        for (Size i = 0u; i < kNameCap; ++i) current[i] = next[i];
    }
    return false;
}

Status DnsClient::resolve(Socket& sock, const uint8_t dns[4], const char* host,
                          Endpoint& out, uint32_t timeout_ms) noexcept {
    if (dns == nullptr || host == nullptr) return Status::InvalidArg;
    uint8_t literal[4]{};
    if (parse_ipv4(host, literal)) {
        for (uint8_t i = 0u; i < 4u; ++i) out.addr[i] = literal[i];
        return Status::Ok;
    }
    const uint16_t xid = next_xid();
    uint8_t q[260]{};
    const Size qn = build_query(q, sizeof(q), host, xid);
    if (qn == 0u) return Status::InvalidArg;
    Endpoint server{};
    for (uint8_t i = 0u; i < 4u; ++i) server.addr[i] = dns[i];
    server.port = 53u;
    Size sent = 0u;
    Status st = sock.send_to(server, q, qn, sent);
    if (st != Status::Ok) return st;
    const bool timed = config::OsTimer::TimeAvailable();
    const uint64_t start = timed ? config::OsTimer::NowMs() : 0u;
    for (uint8_t attempt = 0u; attempt < 8u; ++attempt) {
        uint32_t wait_ms = 500u;
        if (timed) {
            const uint64_t elapsed = config::OsTimer::NowMs() - start;
            if (elapsed >= timeout_ms) break;
            const uint64_t left = timeout_ms - elapsed;
            if (left < wait_ms) wait_ms = static_cast<uint32_t>(left);
        } else if (timeout_ms < wait_ms) {
            wait_ms = timeout_ms;
        }
        Endpoint from{};
        uint8_t rx[512]{};
        Size got = 0u;
        st = sock.recv_from(from, rx, sizeof(rx), got, wait_ms);
        if (st == Status::Timeout) continue;
        if (st != Status::Ok) return st;
        if (from.port != server.port) continue;
        bool same_addr = true;
        for (uint8_t i = 0u; i < 4u; ++i) {
            if (from.addr[i] != server.addr[i]) { same_addr = false; break; }
        }
        if (!same_addr) continue;
        if (parse_answer(rx, got, host, xid, out.addr)) return Status::Ok;
    }
    return Status::Timeout;
}

} // namespace embed::net
