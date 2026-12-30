#include "sntp.hpp"
#include "../config/time_config.hpp"
#include "../time/rtc.hpp"

namespace embed::net::sntp {
namespace {
constexpr uint32_t kNtpOffset = 2208988800u;
constexpr int32_t kMaxRootDelay = 5 * 65536;
constexpr uint32_t kMaxRootDispersion = 5u * 65536u;
uint64_t g_nonce_state = 0x243F6A8885A308D3ull;

uint32_t get_u32(const uint8_t* p) noexcept {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

void put_u64(uint8_t* p, uint64_t v) noexcept {
    for (uint8_t i = 0u; i < 8u; ++i) {
        p[i] = static_cast<uint8_t>(v >> (56u - 8u * i));
    }
}

uint64_t next_nonce() noexcept {
    uint64_t seed = 0x9E3779B97F4A7C15ull;
    if (config::OsTimer::TimeAvailable()) {
        seed ^= config::OsTimer::NowMs();
    }
    Lock lock;
    uint64_t x = g_nonce_state + 0x9E3779B97F4A7C15ull;
    g_nonce_state = x;
    x ^= seed;
    x = (x ^ (x >> 30u)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27u)) * 0x94D049BB133111EBull;
    x ^= x >> 31u;
    return (x == 0u) ? 1u : x;
}

bool same_addr(const uint8_t a[4], const uint8_t b[4]) noexcept {
    for (uint8_t i = 0u; i < 4u; ++i) {
        if (a[i] != b[i]) return false;
    }
    return true;
}
} // namespace

Status query(Factory& factory, const char* server,
             uint32_t timeout_ms, Result& out) noexcept {
    if (server == nullptr) return Status::InvalidArg;

    Socket* s = nullptr;
    Status st = factory.create(Protocol::Udp, s);
    if (st != Status::Ok || s == nullptr) return (st == Status::Ok) ? Status::NoMemory : st;

    Endpoint to{};
    to.port = 123u;
    st = factory.resolve(server, to);
    if (st != Status::Ok) { s->close(); return st; }

    // LI=0, VN=4, Mode=3 (client); transmit timestamp — nonce для проверки originate.
    uint8_t req[48]{};
    req[0] = (0u << 6) | (4u << 3) | 3u;
    put_u64(req + 40u, next_nonce());
    Size sent = 0u;
    st = s->send_to(to, req, sizeof(req), sent);
    if (st != Status::Ok || sent != sizeof(req)) { s->close(); return (st == Status::Ok) ? Status::Aborted : st; }

    uint8_t resp[48]{};
    Endpoint from{};
    Size got = 0u;
    st = s->recv_from(from, resp, sizeof(resp), got, timeout_ms);
    s->close();
    if (st != Status::Ok) return st;
    if (got < 48u) return Status::Corruption;
    if (from.port != 123u || !same_addr(from.addr, to.addr)) return Status::Corruption;

    const uint8_t leap = static_cast<uint8_t>(resp[0] >> 6u);
    if (leap == 3u) return Status::Corruption;
    const uint8_t version = static_cast<uint8_t>((resp[0] >> 3u) & 0x07u);
    if (version < 3u || version > 4u) return Status::Corruption;
    const uint8_t mode = static_cast<uint8_t>(resp[0] & 0x07u);
    if (mode != 4u) return Status::Corruption;

    const uint8_t stratum = resp[1];
    if (stratum == 0u || stratum > 15u) return Status::NotSupported;
    const int8_t poll = static_cast<int8_t>(resp[2]);
    if (poll < 4 || poll > 17) return Status::Corruption;
    const int8_t precision = static_cast<int8_t>(resp[3]);
    if (precision < -30 || precision > 0) return Status::Corruption;

    const int32_t root_delay = static_cast<int32_t>(get_u32(resp + 4u));
    if (root_delay < 0 || root_delay > kMaxRootDelay) return Status::Corruption;
    const uint32_t root_dispersion = get_u32(resp + 8u);
    if (root_dispersion > kMaxRootDispersion) return Status::Corruption;

    for (uint8_t i = 0u; i < 8u; ++i) {
        if (resp[24u + i] != req[40u + i]) return Status::Corruption;
    }

    const uint32_t secs = get_u32(resp + 40u);
    if (secs < kNtpOffset) return Status::Corruption;
    out.epoch_seconds = static_cast<uint64_t>(secs - kNtpOffset);
    out.fraction = get_u32(resp + 44u);
    out.stratum = stratum;
    return Status::Ok;
}

Status sync(Factory& factory, const char* server,
            uint32_t timeout_ms, Result& out,
            const TimeWindow& window) noexcept {
    const Status st = query(factory, server, timeout_ms, out);
    if (st != Status::Ok) return st;
    if (out.epoch_seconds < window.min_epoch_s ||
        out.epoch_seconds > window.max_epoch_s) {
        return Status::Corruption;
    }
    // Дробная часть NTP — 32-битная доля секунды; переводим в миллисекунды.
    const uint32_t ms = static_cast<uint32_t>(
        (static_cast<uint64_t>(out.fraction) * 1000ull) >> 32u);
    const Status t = config::OsTimer::SyncTime(out.epoch_seconds, ms);
    if (t != Status::Ok) return t;
    (void)rtc::WallClock::instance().persist();
    return Status::Ok;
}

} // namespace embed::net::sntp
