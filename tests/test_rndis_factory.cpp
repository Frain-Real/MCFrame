#include "os/net/rndis_factory.hpp"
#include "hal/mock/mock_hal.hpp"

#include <cstdio>

using namespace embed;

namespace {
class Hal final : public usb::Hal {
public:
    Status ep0_write(const void*, Size) noexcept override { return Status::Ok; }
    Status ep0_read(void*, Size, Size& got) noexcept override { got = 0u; return Status::Timeout; }
    Status ep_write(uint8_t ep, const void* d, Size n) noexcept override {
        ++writes_;
        ep_ = ep; len_ = n;
        if (n <= sizeof(buf_)) { const auto* p = static_cast<const uint8_t*>(d); for (Size i = 0; i < n; ++i) buf_[i] = p[i]; }
        last_ep_ = ep; last_len_ = n;
        if (n <= sizeof(last_buf_)) { const auto* p = static_cast<const uint8_t*>(d); for (Size i = 0; i < n; ++i) last_buf_[i] = p[i]; }
        return Status::Ok;
    }
    Status ep_read(uint8_t, void*, Size, Size& got) noexcept override { got = 0u; return Status::NotSupported; }
    void stall_ep0() noexcept override {}
    uint8_t ep_ = 0u; Size len_ = 0u; uint8_t buf_[2048]{};
    uint8_t last_ep_ = 0u; Size last_len_ = 0u; uint8_t last_buf_[2048]{};
    uint32_t writes_ = 0u;
};

namespace {
uint16_t csum(const uint8_t* p, Size n) {
    uint32_t s = 0u;
    for (Size i = 0; i + 1u < n; i += 2u) s += static_cast<uint16_t>((p[i] << 8) | p[i + 1u]);
    if (n & 1u) s += static_cast<uint16_t>(p[n - 1u] << 8);
    while (s >> 16) s = (s & 0xFFFFu) + (s >> 16);
    return static_cast<uint16_t>(~s);
}
void put16(uint8_t* p, uint16_t v) { p[0] = static_cast<uint8_t>(v >> 8); p[1] = static_cast<uint8_t>(v); }
void put32(uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v); }
uint32_t get32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }

struct Peer {
    Hal* hal = nullptr;
    usb::rndis::Rndis* rndis = nullptr;
    uint8_t dev_mac[6]{};
    uint8_t host_mac[6]{0x02,0x4D,0x43,0,0,0x99};
    uint8_t dev_ip[4]{};
    uint8_t host_ip[4]{};
    bool arp_done = false;
    bool synack_done = false;
    bool udp_done = false;
    bool rst_on_syn = false;
    bool no_synack = false;
    bool rst_on_poll = false;
    uint16_t syn_window = 0u;
    uint32_t peer_ack = 0u;
    uint32_t host_seq = 0u;
    uint16_t host_port = 0u;
    uint16_t dev_port = 0u;

    void feed(const uint8_t* frame, Size len) {
        uint8_t pkt[44 + 1536]{};
        auto le32 = [](uint8_t* p, uint32_t v) {
            p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); p[2] = uint8_t(v >> 16); p[3] = uint8_t(v >> 24);
        };
        le32(pkt, 1u); le32(pkt + 4, static_cast<uint32_t>(44u + len));
        le32(pkt + 8, 36u); le32(pkt + 12, static_cast<uint32_t>(len));
        for (Size i = 0; i < len; ++i) pkt[44u + i] = frame[i];
        if (rndis->receive(pkt, 44u + len) == Status::Ok) rndis->pop_rx();
    }

    void send_tcp(uint8_t flags, uint32_t seq, const uint8_t* data, Size len,
                  uint16_t win = 8192u, bool ip_opts = false) {
        uint8_t out[14 + 24 + 20 + 1460]{};
        for (int i = 0; i < 6; ++i) { out[i] = dev_mac[i]; out[6 + i] = host_mac[i]; }
        put16(out + 12, 0x0800u);
        uint8_t* ip = out + 14;
        const Size iphdr = ip_opts ? 24u : 20u;
        ip[0] = static_cast<uint8_t>(0x40u | (iphdr / 4u));
        put16(ip + 2, static_cast<uint16_t>(iphdr + 20u + len));
        ip[8] = 64u; ip[9] = 6u;
        for (int i = 0; i < 4; ++i) { ip[12 + i] = host_ip[i]; ip[16 + i] = dev_ip[i]; }
        put16(ip + 10, csum(ip, iphdr));
        uint8_t* tcp = ip + iphdr;
        put16(tcp + 0, host_port); put16(tcp + 2, dev_port);
        put32(tcp + 4, seq); put32(tcp + 8, peer_ack);
        tcp[12] = 5u << 4u; tcp[13] = flags;
        put16(tcp + 14, win);
        for (Size i = 0u; i < len; ++i) tcp[20u + i] = data[i];
        uint8_t cbuf[12 + 20 + 1460]{};
        for (int i = 0; i < 4; ++i) { cbuf[i] = host_ip[i]; cbuf[4 + i] = dev_ip[i]; }
        cbuf[9] = 6u; put16(cbuf + 10, static_cast<uint16_t>(20u + len));
        for (Size i = 0u; i < 20u + len; ++i) cbuf[12u + i] = tcp[i];
        put16(tcp + 16, csum(cbuf, static_cast<Size>(12u + 20u + len)));
        feed(out, 14u + iphdr + 20u + len);
    }

    void send_udp_frame(uint16_t sport, uint16_t dport, const uint8_t dst_ip[4],
                        const uint8_t* data, Size len, uint16_t udp_len_override = 0u) {
        uint8_t out[14 + 20 + 8 + 64]{};
        for (int i = 0; i < 6; ++i) { out[i] = dev_mac[i]; out[6 + i] = host_mac[i]; }
        put16(out + 12, 0x0800u);
        uint8_t* ip = out + 14;
        ip[0] = 0x45; put16(ip + 2, static_cast<uint16_t>(20u + 8u + len));
        ip[8] = 64; ip[9] = 17;
        for (int i = 0; i < 4; ++i) { ip[12 + i] = host_ip[i]; ip[16 + i] = dst_ip[i]; }
        put16(ip + 10, csum(ip, 20u));
        uint8_t* udp = ip + 20;
        put16(udp + 0, sport); put16(udp + 2, dport);
        put16(udp + 4, udp_len_override != 0u ? udp_len_override
                                              : static_cast<uint16_t>(8u + len));
        for (Size i = 0u; i < len; ++i) udp[8u + i] = data[i];
        feed(out, 14u + 20u + 8u + len);
    }

    void pump() {
        if (hal == nullptr) return;
        if (rst_on_poll) {
            rst_on_poll = false;
            send_tcp(0x04u, host_seq, nullptr, 0u);
            hal->len_ = 0u;
            return;
        }
        if (hal->ep_ != 0x83u || hal->len_ < 44u + 42u) return;
        const uint8_t* f = hal->buf_ + 44u;          // RNDIS packet header
        const Size flen = hal->len_ - 44u;
        (void)flen;
        const uint16_t type = static_cast<uint16_t>((f[12] << 8) | f[13]);
        if (type == 0x0806u && !arp_done) {
            uint8_t r[42]{};
            for (int i = 0; i < 6; ++i) { r[i] = f[6 + i]; r[6 + i] = host_mac[i]; }
            put16(r + 12, 0x0806u);
            r[14] = 0; r[15] = 1; r[16] = 8; r[17] = 0; r[18] = 6; r[19] = 4;
            put16(r + 20, 2u);
            for (int i = 0; i < 6; ++i) r[22 + i] = host_mac[i];
            for (int i = 0; i < 4; ++i) r[28 + i] = host_ip[i];
            for (int i = 0; i < 6; ++i) r[32 + i] = f[22 + i];
            for (int i = 0; i < 4; ++i) r[38 + i] = dev_ip[i];
            feed(r, sizeof(r));
            arp_done = true;
            hal->len_ = 0u;
            return;
        }
        if (type == 0x0800u && !synack_done && !no_synack) {
            const uint8_t* ip = f + 14;
            if (ip[9] != 6u) return;
            const Size ihl = Size(ip[0] & 0x0Fu) * 4u;
            const uint8_t* tcp = ip + ihl;
            if ((tcp[13] & 0x02u) == 0u) return;
            const uint16_t sport = static_cast<uint16_t>((tcp[0] << 8) | tcp[1]);
            const uint16_t dport = static_cast<uint16_t>((tcp[2] << 8) | tcp[3]);
            dev_port = sport;
            host_port = dport;
            peer_ack = get32(tcp + 4) + 1u;
            syn_window = static_cast<uint16_t>((tcp[14] << 8) | tcp[15]);
            if (rst_on_syn) {
                uint8_t out[14 + 20 + 20]{};
                for (int i = 0; i < 6; ++i) { out[i] = dev_mac[i]; out[6 + i] = host_mac[i]; }
                put16(out + 12, 0x0800u);
                uint8_t* oip = out + 14;
                oip[0] = 0x45; put16(oip + 2, 40u); oip[8] = 64; oip[9] = 6;
                for (int i = 0; i < 4; ++i) { oip[12 + i] = host_ip[i]; oip[16 + i] = dev_ip[i]; }
                put16(oip + 10, csum(oip, 20u));
                uint8_t* ot = oip + 20;
                put16(ot + 0, dport); put16(ot + 2, sport);
                put32(ot + 4, 0u); put32(ot + 8, get32(tcp + 4) + 1u);
                ot[12] = 5u << 4u; ot[13] = 0x14u;
                uint8_t ps[12 + 20]{};
                for (int i = 0; i < 4; ++i) { ps[i] = oip[12 + i]; ps[4 + i] = oip[16 + i]; }
                ps[9] = 6; put16(ps + 10, 20u);
                for (int i = 0; i < 20; ++i) ps[12 + i] = ot[i];
                put16(ot + 16, csum(ps, sizeof(ps)));
                feed(out, sizeof(out));
                synack_done = true;
                hal->len_ = 0u;
                return;
            }
            uint8_t out[14 + 20 + 20]{};
            for (int i = 0; i < 6; ++i) { out[i] = dev_mac[i]; out[6 + i] = host_mac[i]; }
            put16(out + 12, 0x0800u);
            uint8_t* oip = out + 14;
            oip[0] = 0x45; put16(oip + 2, 40u); oip[8] = 64; oip[9] = 6;
            for (int i = 0; i < 4; ++i) { oip[12 + i] = host_ip[i]; oip[16 + i] = dev_ip[i]; }
            put16(oip + 10, csum(oip, 20u));
            uint8_t* ot = oip + 20;
            put16(ot + 0, dport); put16(ot + 2, sport);
            put32(ot + 4, 0x5000u);
            put32(ot + 8, get32(tcp + 4) + 1u);
            ot[12] = 5u << 4u; ot[13] = 0x12u;
            put16(ot + 14, 8192u);
            uint8_t ps[12 + 20]{};
            for (int i = 0; i < 4; ++i) { ps[i] = oip[12 + i]; ps[4 + i] = oip[16 + i]; }
            ps[9] = 6; put16(ps + 10, 20u);
            for (int i = 0; i < 20; ++i) ps[12 + i] = ot[i];
            put16(ot + 16, csum(ps, sizeof(ps)));
            feed(out, sizeof(out));
            synack_done = true;
            hal->len_ = 0u;
        }
        if (type == 0x0800u && synack_done && !udp_done) {
            const uint8_t* ip = f + 14;
            if (ip[9] != 17u) return;
            const Size ihl = Size(ip[0] & 0x0Fu) * 4u;
            const uint8_t* udp = ip + ihl;
            const uint16_t sport = static_cast<uint16_t>((udp[0] << 8) | udp[1]);
            const uint16_t dport = static_cast<uint16_t>((udp[2] << 8) | udp[3]);
            uint8_t out[14 + 20 + 8 + 2]{};
            for (int i = 0; i < 6; ++i) { out[i] = dev_mac[i]; out[6 + i] = host_mac[i]; }
            put16(out + 12, 0x0800u);
            uint8_t* oip = out + 14;
            oip[0] = 0x45; put16(oip + 2, 30u); oip[8] = 64; oip[9] = 17;
            for (int i = 0; i < 4; ++i) { oip[12 + i] = host_ip[i]; oip[16 + i] = dev_ip[i]; }
            put16(oip + 10, csum(oip, 20u));
            uint8_t* ou = oip + 20;
            put16(ou + 0, dport); put16(ou + 2, sport);
            put16(ou + 4, 10u);
            ou[8] = 'O'; ou[9] = 'K';
            feed(out, sizeof(out));
            udp_done = true;
            hal->len_ = 0u;
        }
    }
};

struct TcpFrame {
    bool ok = false;
    bool checksum_ok = false;
    uint8_t flags = 0u;
    uint32_t seq = 0u;
    uint32_t ack = 0u;
    uint16_t window = 0u;
};

TcpFrame last_tcp(const Hal& hal) {
    TcpFrame r{};
    if (hal.last_ep_ != 0x83u || hal.last_len_ < 44u + 54u) return r;
    const uint8_t* f = hal.last_buf_ + 44u;
    const Size flen = hal.last_len_ - 44u;
    if (flen < 14u + 20u + 20u || ((uint16_t(f[12]) << 8) | f[13]) != 0x0800u) return r;
    const uint8_t* ip = f + 14u;
    if (ip[9] != 6u) return r;
    const Size ihl = static_cast<Size>(ip[0] & 0x0Fu) * 4u;
    if (ihl < 20u || ihl + 20u > flen - 14u) return r;
    const uint16_t total = static_cast<uint16_t>((ip[2] << 8) | ip[3]);
    if (Size(total) < ihl + 20u || Size(total) > flen - 14u) return r;
    const uint8_t* tcp = ip + ihl;
    const Size thl = static_cast<Size>((tcp[12] >> 4) & 0x0Fu) * 4u;
    if (thl < 20u || ihl + thl > Size(total)) return r;
    r.ok = true;
    r.flags = tcp[13];
    r.seq = get32(tcp + 4);
    r.ack = get32(tcp + 8);
    r.window = static_cast<uint16_t>((tcp[14] << 8) | tcp[15]);
    const Size seg_len = Size(total) - ihl;
    uint32_t s = 0u;
    s += static_cast<uint16_t>((ip[12] << 8) | ip[13]);
    s += static_cast<uint16_t>((ip[14] << 8) | ip[15]);
    s += static_cast<uint16_t>((ip[16] << 8) | ip[17]);
    s += static_cast<uint16_t>((ip[18] << 8) | ip[19]);
    s += 0x0006u;
    s += static_cast<uint16_t>(seg_len);
    for (Size i = 0u; i + 1u < seg_len; i += 2u) {
        s += static_cast<uint16_t>((tcp[i] << 8) | tcp[i + 1u]);
    }
    if ((seg_len & 1u) != 0u) s += static_cast<uint16_t>(tcp[seg_len - 1u] << 8);
    while ((s >> 16) != 0u) s = (s & 0xFFFFu) + (s >> 16);
    r.checksum_ok = (csum(ip, ihl) == 0u) && (static_cast<uint16_t>(~s) == 0u);
    return r;
}

bool last_udp_ports(const Hal& hal, uint16_t& dev_port, uint16_t& host_port) {
    if (hal.last_ep_ != 0x83u || hal.last_len_ < 44u + 14u + 20u + 8u) return false;
    const uint8_t* f = hal.last_buf_ + 44u;
    if (((uint16_t(f[12]) << 8) | f[13]) != 0x0800u) return false;
    const uint8_t* ip = f + 14u;
    if (ip[9] != 17u) return false;
    const Size ihl = static_cast<Size>(ip[0] & 0x0Fu) * 4u;
    const uint8_t* udp = ip + ihl;
    dev_port = static_cast<uint16_t>((udp[0] << 8) | udp[1]);
    host_port = static_cast<uint16_t>((udp[2] << 8) | udp[3]);
    return true;
}
}

int total = 0, failed = 0;
void check(const char* what, bool ok) { ++total; if (!ok) ++failed; std::printf("  [%s] %s\n", ok ? "OK  " : "FAIL", what); }
}

int main() {
    std::puts("RNDIS net::Factory:");
    Hal hal;
    usb::rndis::Rndis rndis;
    net::RndisNetConfig cfg{};
    cfg.ip[0] = 10; cfg.ip[1] = 0; cfg.ip[2] = 0; cfg.ip[3] = 2;
    cfg.gw[0] = 10; cfg.gw[1] = 0; cfg.gw[2] = 0; cfg.gw[3] = 1;
    net::RndisFactory f(rndis, hal, cfg);
    check("init", f.init() == Status::Ok);
    net::Endpoint ep{};
    check("resolve ip", f.resolve("10.1.2.3", ep) == Status::Ok &&
          ep.addr[0] == 10 && ep.addr[3] == 3);
    net::Socket* s = nullptr;
    check("create tcp", f.create(net::Protocol::Tcp, s) == Status::Ok && s != nullptr);
    check("tcp open", s != nullptr && s->open());
    Peer peer;
    peer.hal = &hal;
    peer.rndis = &rndis;
    for (int i = 0; i < 6; ++i) peer.dev_mac[i] = cfg.mac[i];
    for (int i = 0; i < 4; ++i) { peer.dev_ip[i] = cfg.ip[i]; peer.host_ip[i] = cfg.gw[i]; }
    f.set_pump([](void* ctx) noexcept -> Status { static_cast<Peer*>(ctx)->pump(); return Status::Ok; }, &peer);
    net::Endpoint remote{10,0,0,1,80};
    check("tcp connect (ARP/SYN)", s != nullptr && s->connect(remote, 50u) == Status::Ok);
    Size sent = 0u;
    check("tcp send", s != nullptr && s->send("GET", 3u, sent) == Status::Ok && sent == 3u);
    if (s != nullptr) s->close();
    check("create udp", f.create(net::Protocol::Udp, s) == Status::Ok && s != nullptr);
    if (s != nullptr) {
        Size us = 0u;
        check("udp send", s->send_to(net::Endpoint{10,0,0,1,53}, "Q", 1u, us) == Status::Ok && us == 1u);
        uint8_t u[8]{};
        Size got = 0u;
        net::Endpoint from{};
        check("udp recv", s->recv_from(from, u, sizeof(u), got, 50u) == Status::Ok &&
              got == 2u && u[0] == 'O' && u[1] == 'K');
        s->close();
    }
    net::Socket* t = nullptr;
    check("tcp2 create", f.create(net::Protocol::Tcp, t) == Status::Ok && t != nullptr);
    peer.synack_done = false;
    check("tcp2 connect", t != nullptr && t->connect(remote, 50u) == Status::Ok);
    peer.host_seq = 0x5001u;
    check("tcp window 8192", peer.syn_window == 8192u);
    TcpFrame tf = last_tcp(hal);
    check("tcp handshake ack", tf.ok && tf.checksum_ok && tf.flags == 0x10u && tf.window == 8192u);

    uint8_t payload[8192];
    for (Size i = 0u; i < sizeof(payload); ++i) payload[i] = static_cast<uint8_t>(i * 37u + 11u);
    const Size chunks[6] = {1460u, 1460u, 1460u, 1460u, 1460u, 892u};
    Size off = 0u;
    bool burst_ok = true;
    for (Size k = 0u; k < 6u; ++k) {
        peer.send_tcp(0x18u, peer.host_seq, payload + off, chunks[k]);
        off += chunks[k];
        peer.host_seq += static_cast<uint32_t>(chunks[k]);
        tf = last_tcp(hal);
        if (!(tf.ok && tf.checksum_ok && tf.flags == 0x10u && tf.ack == peer.host_seq &&
              tf.window == static_cast<uint16_t>(8192u - off))) burst_ok = false;
    }
    check("tcp window tracks buffer", burst_ok);

    uint8_t extra[100];
    for (Size i = 0u; i < sizeof(extra); ++i) extra[i] = static_cast<uint8_t>(0xA0u + i);
    peer.send_tcp(0x18u, peer.host_seq, extra, sizeof(extra));
    tf = last_tcp(hal);
    check("tcp overflow not acked", tf.ok && tf.checksum_ok && tf.ack == peer.host_seq && tf.window == 0u);

    uint8_t rbuf[8192];
    Size rgot = 0u;
    Status rst = t != nullptr ? t->recv(rbuf, sizeof(rbuf), rgot, 50u) : Status::Unavailable;
    bool data_ok = (rst == Status::Ok && rgot == sizeof(payload));
    if (data_ok) for (Size i = 0u; i < sizeof(payload); ++i) if (rbuf[i] != payload[i]) { data_ok = false; break; }
    check("tcp received full window", data_ok);
    tf = last_tcp(hal);
    check("tcp window reopened", tf.ok && tf.checksum_ok && tf.flags == 0x10u && tf.ack == peer.host_seq && tf.window == 8192u);

    peer.send_tcp(0x18u, peer.host_seq, extra, sizeof(extra));
    peer.host_seq += sizeof(extra);
    tf = last_tcp(hal);
    check("tcp accepts retransmit", tf.ok && tf.checksum_ok && tf.ack == peer.host_seq && tf.window == 8092u);
    rgot = 0u;
    rst = t != nullptr ? t->recv(rbuf, sizeof(extra), rgot, 50u) : Status::Unavailable;
    check("tcp delivers retransmit", rst == Status::Ok && rgot == sizeof(extra) &&
          rbuf[0] == extra[0] && rbuf[99] == extra[99]);

    uint32_t seq_before = peer.host_seq;
    peer.send_tcp(0x18u, seq_before - static_cast<uint32_t>(sizeof(extra)), extra, sizeof(extra));
    tf = last_tcp(hal);
    check("tcp drops duplicate", tf.ok && tf.checksum_ok && tf.ack == seq_before && tf.window == 8192u);
    peer.send_tcp(0x18u, seq_before, reinterpret_cast<const uint8_t*>("XYZ"), 3u);
    peer.host_seq += 3u;
    tf = last_tcp(hal);
    check("tcp accepts after duplicate", tf.ok && tf.checksum_ok && tf.ack == peer.host_seq && tf.window == 8189u);
    rgot = 0u;
    rst = t != nullptr ? t->recv(rbuf, 3u, rgot, 50u) : Status::Unavailable;
    check("tcp skips duplicate bytes", rst == Status::Ok && rgot == 3u &&
          rbuf[0] == 'X' && rbuf[1] == 'Y' && rbuf[2] == 'Z');

    peer.send_tcp(0x18u, peer.host_seq + 7u, reinterpret_cast<const uint8_t*>("GAP"), 3u);
    tf = last_tcp(hal);
    check("tcp drops out-of-order", tf.ok && tf.checksum_ok && tf.ack == peer.host_seq && tf.window == 8192u);
    peer.send_tcp(0x18u, peer.host_seq, reinterpret_cast<const uint8_t*>("OK!"), 3u);
    peer.host_seq += 3u;
    tf = last_tcp(hal);
    check("tcp accepts after gap", tf.ok && tf.checksum_ok && tf.ack == peer.host_seq && tf.window == 8189u);
    rgot = 0u;
    rst = t != nullptr ? t->recv(rbuf, 3u, rgot, 50u) : Status::Unavailable;
    check("tcp delivers after gap", rst == Status::Ok && rgot == 3u &&
          rbuf[0] == 'O' && rbuf[1] == 'K' && rbuf[2] == '!');

    const uint8_t tail[3] = {'B', 'Y', 'E'};
    peer.send_tcp(0x19u, peer.host_seq, tail, sizeof(tail));
    peer.host_seq += static_cast<uint32_t>(sizeof(tail)) + 1u;    // данные и FIN
    tf = last_tcp(hal);
    check("tcp fin data acked", tf.ok && tf.checksum_ok && tf.flags == 0x10u &&
          tf.ack == peer.host_seq && tf.window == 8189u);
    rgot = 0u;
    rst = t != nullptr ? t->recv(rbuf, 3u, rgot, 50u) : Status::Unavailable;
    check("tcp fin data delivered", rst == Status::Ok && rgot == 3u &&
          rbuf[0] == 'B' && rbuf[1] == 'Y' && rbuf[2] == 'E');
    rgot = 0u;
    rst = t != nullptr ? t->recv(rbuf, 1u, rgot, 50u) : Status::Unavailable;
    check("tcp closed after fin", rst == Status::Unavailable && rgot == 0u);
    if (t != nullptr) t->close();

    // --- TCP correctness: window, address/ihl filtering, FIN, RST ---
    net::Socket* u = nullptr;
    check("tcp3 create", f.create(net::Protocol::Tcp, u) == Status::Ok && u != nullptr);
    peer.synack_done = false;
    peer.rst_on_syn = false;
    check("tcp3 connect", u != nullptr && u->connect(remote, 50u) == Status::Ok);
    peer.host_seq = 0x5001u;
    const uint32_t dev_start = peer.peer_ack;

    uint8_t sendbuf[9000]{};
    for (Size i = 0u; i < sizeof(sendbuf); ++i) sendbuf[i] = static_cast<uint8_t>(i * 13u + 7u);
    Size dsent = 0u;
    check("tcp send respects peer window",
          u != nullptr && u->send(sendbuf, sizeof(sendbuf), dsent) == Status::Ok &&
          dsent == 8192u);
    tf = last_tcp(hal);
    check("tcp windowed last segment",
          tf.ok && tf.checksum_ok && (tf.flags & 0x18u) == 0x18u &&
          (tf.seq + 152u) == dev_start + 8192u);
    dsent = 55u;
    check("tcp send blocked by zero window",
          u != nullptr && u->send(sendbuf, 1u, dsent) == Status::Busy && dsent == 0u);

    peer.peer_ack = dev_start + 8192u;
    peer.send_tcp(0x10u, peer.host_seq, nullptr, 0u, 4096u);
    dsent = 0u;
    check("tcp send respects new window",
          u != nullptr && u->send(sendbuf, 5000u, dsent) == Status::Ok && dsent == 4096u);
    peer.peer_ack += 4096u;
    peer.send_tcp(0x10u, peer.host_seq, nullptr, 0u, 8192u);
    dsent = 0u;
    check("tcp send after window reopen",
          u != nullptr && u->send(sendbuf, 3u, dsent) == Status::Ok && dsent == 3u);

    uint32_t wr = hal.writes_;
    peer.host_ip[3] ^= 0x0Fu;
    peer.send_tcp(0x18u, peer.host_seq, reinterpret_cast<const uint8_t*>("BAD"), 3u);
    peer.host_ip[3] ^= 0x0Fu;
    check("tcp rejects foreign source ip", hal.writes_ == wr);
    peer.dev_ip[3] ^= 0x0Fu;
    peer.send_tcp(0x18u, peer.host_seq, reinterpret_cast<const uint8_t*>("BAD"), 3u);
    peer.dev_ip[3] ^= 0x0Fu;
    check("tcp rejects foreign destination ip", hal.writes_ == wr);

    peer.send_tcp(0x18u, peer.host_seq, reinterpret_cast<const uint8_t*>("OPT"), 3u, 8192u, true);
    peer.host_seq += 3u;
    tf = last_tcp(hal);
    check("tcp accepts ip options/ihl",
          tf.ok && tf.checksum_ok && tf.flags == 0x10u && tf.ack == peer.host_seq);
    uint8_t r3[4]{};
    Size rg = 0u;
    check("tcp delivers data after ip options",
          u != nullptr && u->recv(r3, sizeof(r3), rg, 50u) == Status::Ok &&
          rg == 3u && r3[0] == 'O' && r3[1] == 'P' && r3[2] == 'T');

    peer.send_tcp(0x11u, peer.host_seq, nullptr, 0u);
    peer.host_seq += 1u;
    tf = last_tcp(hal);
    check("tcp fin acked",
          tf.ok && tf.checksum_ok && tf.flags == 0x10u && tf.ack == peer.host_seq);
    rg = 7u;
    check("tcp recv closedbypeer",
          u != nullptr && u->recv(r3, 1u, rg, 50u) == Status::Unavailable && rg == 0u);
    wr = hal.writes_;
    if (u != nullptr) u->close();
    tf = last_tcp(hal);
    check("tcp close in closedbypeer sends fin",
          hal.writes_ == wr + 1u && tf.ok && tf.checksum_ok && (tf.flags & 0x01u) != 0u);

    net::Socket* v = nullptr;
    check("tcp4 create", f.create(net::Protocol::Tcp, v) == Status::Ok && v != nullptr);
    peer.synack_done = false;
    peer.rst_on_syn = true;
    check("tcp connect refused by rst",
          v != nullptr && v->connect(remote, 50u) == Status::Unavailable);
    peer.rst_on_syn = false;
    check("tcp rst connect socket closed", v != nullptr && !v->open());
    if (v != nullptr) v->close();

    net::Socket* w = nullptr;
    check("tcp5 create", f.create(net::Protocol::Tcp, w) == Status::Ok && w != nullptr);
    peer.synack_done = false;
    check("tcp5 connect", w != nullptr && w->connect(remote, 50u) == Status::Ok);
    peer.host_seq = 0x5001u;
    peer.send_tcp(0x04u, peer.host_seq, nullptr, 0u);
    check("tcp rst closes socket", w != nullptr && !w->open());
    Size rsent = 9u;
    check("tcp send after rst unavailable",
          w != nullptr && w->send("x", 1u, rsent) == Status::Unavailable && rsent == 0u);
    Size rg2 = 9u; uint8_t rb[1]{};
    check("tcp recv after rst unavailable",
          w != nullptr && w->recv(rb, 1u, rg2, 50u) == Status::Unavailable && rg2 == 0u);
    if (w != nullptr) w->close();

    // --- TCP connect timeout closes the socket ---
    net::Socket* c1 = nullptr;
    check("tcp6 create", f.create(net::Protocol::Tcp, c1) == Status::Ok && c1 != nullptr);
    peer.synack_done = false;
    peer.no_synack = true;
    check("tcp connect timeout",
          c1 != nullptr && c1->connect(remote, 50u) == Status::Timeout);
    check("tcp connect timeout closes socket", c1 != nullptr && !c1->open());
    peer.no_synack = false;
    if (c1 != nullptr) c1->close();

    // --- RST while recv() waits returns Unavailable ---
    net::Socket* c2 = nullptr;
    check("tcp7 create", f.create(net::Protocol::Tcp, c2) == Status::Ok && c2 != nullptr);
    peer.synack_done = false;
    check("tcp7 connect", c2 != nullptr && c2->connect(remote, 50u) == Status::Ok);
    peer.host_seq = 0x5001u;
    peer.rst_on_poll = true;
    Size r2 = 7u;
    uint8_t rb2[4]{};
    check("tcp recv rst unavailable",
          c2 != nullptr && c2->recv(rb2, sizeof(rb2), r2, 50u) == Status::Unavailable && r2 == 0u);
    check("tcp rst during recv closes socket", c2 != nullptr && !c2->open());
    if (c2 != nullptr) c2->close();

    // --- Stale/out-of-range ACK must not update the send window ---
    net::Socket* c3 = nullptr;
    check("tcp8 create", f.create(net::Protocol::Tcp, c3) == Status::Ok && c3 != nullptr);
    peer.synack_done = false;
    check("tcp8 connect", c3 != nullptr && c3->connect(remote, 50u) == Status::Ok);
    peer.host_seq = 0x5001u;
    const uint32_t c3_start = peer.peer_ack;
    Size c3sent = 0u;
    check("tcp8 send 100",
          c3 != nullptr && c3->send(sendbuf, 100u, c3sent) == Status::Ok && c3sent == 100u);
    peer.peer_ack = c3_start - 1u;
    peer.send_tcp(0x10u, peer.host_seq, nullptr, 0u, 0u);
    c3sent = 0u;
    check("tcp stale ack does not close window",
          c3 != nullptr && c3->send(sendbuf, 100u, c3sent) == Status::Ok && c3sent == 100u);
    peer.peer_ack = c3_start + 1000u;
    peer.send_tcp(0x10u, peer.host_seq, nullptr, 0u, 0u);
    c3sent = 0u;
    check("tcp ack beyond sent data ignored",
          c3 != nullptr && c3->send(sendbuf, 50u, c3sent) == Status::Ok && c3sent == 50u);
    peer.peer_ack = c3_start + 250u;
    peer.send_tcp(0x10u, peer.host_seq, nullptr, 0u, 1024u);
    c3sent = 0u;
    check("tcp valid ack updates window",
          c3 != nullptr && c3->send(sendbuf, 2048u, c3sent) == Status::Ok && c3sent == 1024u);
    if (c3 != nullptr) c3->close();

    // --- UDP destination IP and length checks ---
    net::Socket* c4 = nullptr;
    check("udp2 create", f.create(net::Protocol::Udp, c4) == Status::Ok && c4 != nullptr);
    Size c4sent = 0u;
    check("udp2 send_to",
          c4 != nullptr &&
          c4->send_to(net::Endpoint{10,0,0,1,53}, "Q", 1u, c4sent) == Status::Ok &&
          c4sent == 1u);
    uint16_t c4_dev_port = 0u, c4_host_port = 0u;
    check("udp2 ports", last_udp_ports(hal, c4_dev_port, c4_host_port) &&
          c4_dev_port != 0u && c4_host_port == 53u);
    uint8_t u2[16]{};
    Size u2got = 5u;
    net::Endpoint u2from{};
    const uint8_t foreign_ip[4] = {10, 0, 0, 9};
    peer.send_udp_frame(c4_host_port, c4_dev_port, foreign_ip,
                        reinterpret_cast<const uint8_t*>("NO"), 2u);
    check("udp drops foreign destination ip",
          c4 != nullptr && c4->recv_from(u2from, u2, sizeof(u2), u2got, 50u) == Status::Timeout &&
          u2got == 0u);
    peer.send_udp_frame(c4_host_port, c4_dev_port, cfg.ip,
                        reinterpret_cast<const uint8_t*>("OK"), 2u);
    u2got = 0u;
    check("udp accepts local destination ip",
          c4 != nullptr && c4->recv_from(u2from, u2, sizeof(u2), u2got, 50u) == Status::Ok &&
          u2got == 2u && u2[0] == 'O' && u2[1] == 'K' && u2from.port == 53u);
    peer.send_udp_frame(c4_host_port, c4_dev_port, cfg.ip,
                        reinterpret_cast<const uint8_t*>("LONG"), 4u, 13u);
    u2got = 5u;
    check("udp drops length beyond ip payload",
          c4 != nullptr && c4->recv_from(u2from, u2, sizeof(u2), u2got, 50u) == Status::Timeout &&
          u2got == 0u);
    peer.send_udp_frame(c4_host_port, c4_dev_port, cfg.ip,
                        reinterpret_cast<const uint8_t*>("ABCD"), 4u, 10u);
    u2got = 0u;
    check("udp uses udp length field",
          c4 != nullptr && c4->recv_from(u2from, u2, sizeof(u2), u2got, 50u) == Status::Ok &&
          u2got == 2u && u2[0] == 'A' && u2[1] == 'B');
    const uint8_t bcast_ip[4] = {255, 255, 255, 255};
    peer.send_udp_frame(c4_host_port, c4_dev_port, bcast_ip,
                        reinterpret_cast<const uint8_t*>("DH"), 2u);
    u2got = 0u;
    check("udp accepts broadcast destination",
          c4 != nullptr && c4->recv_from(u2from, u2, sizeof(u2), u2got, 50u) == Status::Ok &&
          u2got == 2u && u2[0] == 'D' && u2[1] == 'H');
    if (c4 != nullptr) c4->close();

    std::printf("%d/%d проверок пройдено%s\n", total - failed, total,
                failed == 0 ? " — все тесты пройдены" : " — ЕСТЬ ОШИБКИ");
    return failed == 0 ? 0 : 1;
}
