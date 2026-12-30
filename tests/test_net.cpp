// Сетевой слой: сокеты, MQTT, HTTP, SNTP на сценарии в памяти (проверяется протокол, не lwIP).
#include "os/net/http.hpp"
#include "os/net/mqtt.hpp"
#include "os/net/tls.hpp"
#include "os/shell/net_shell.hpp"
#include "os/net/ca_store.hpp"
#include "os/net/dhcp.hpp"
#include "os/net/dns.hpp"
#include "hal/mock/mock_hal.hpp"
#include "os/net/sntp.hpp"
#include "os/time/rtc.hpp"
#include "os/config/time_config.hpp"

#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <utility>

using namespace embed;
using namespace embed::net;

namespace {
int g_total = 0;
int g_failed = 0;
void check(const char* what, bool ok) {
    ++g_total;
    if (!ok) ++g_failed;
    std::printf("  [%s] %s\n", ok ? "OK  " : "FAIL", what);
}

class ScriptSocket final : public net::Socket {
public:
    void reset() noexcept {
        rx_len_ = tx_len_ = 0u;
        rx_pos_ = 0u;
        open_ = false;
        bound_ = false;
        eof_ = false;
        send_limit_ = 0u;
        send_hook_ = nullptr;
        send_hook_ctx_ = nullptr;
    }
    void push(const void* p, Size n) noexcept {
        const auto* b = static_cast<const uint8_t*>(p);
        for (Size i = 0u; i < n && rx_len_ < sizeof(rx_); ++i) rx_[rx_len_++] = b[i];
    }
    void mark_eof() noexcept { eof_ = true; }
    Status connect(const net::Endpoint& ep, uint32_t) noexcept override {
        ep_ = ep;
        open_ = true;
        for (uint32_t i = 0u; i < connect_advance_ms; ++i) config::OsTimer::TickIsr();
        return Status::Ok;
    }
    Status send(const void* p, Size n, Size& sent) noexcept override {
        if (send_hook_ != nullptr) {
            return send_hook_(send_hook_ctx_, static_cast<const uint8_t*>(p), n, sent);
        }
        return send_raw(p, n, sent);
    }
    Status send_raw(const void* p, Size n, Size& sent) noexcept {
        const auto* b = static_cast<const uint8_t*>(p);
        Size limit = n;
        if (send_limit_ != 0u && limit > send_limit_) limit = send_limit_;
        Size copied = 0u;
        for (Size i = 0u; i < limit && tx_len_ < sizeof(tx_); ++i) {
            tx_[tx_len_++] = b[i];
            ++copied;
        }
        sent = copied;
        return Status::Ok;
    }
    Status recv(void* p, Size cap, Size& got, uint32_t) noexcept override {
        got = 0u;
        if (!open_) return Status::Unavailable;
        for (uint32_t i = 0u; i < recv_advance_ms; ++i) config::OsTimer::TickIsr();
        if (rx_pos_ >= rx_len_) return eof_ ? Status::Unavailable : Status::Timeout;
        Size n = 0u;
        auto* out = static_cast<uint8_t*>(p);
        while (n < cap && rx_pos_ < rx_len_) out[n++] = rx_[rx_pos_++];
        got = n;
        return Status::Ok;
    }
    Status send_to(const net::Endpoint&, const void* p, Size n, Size& sent) noexcept override {
        open_ = true;
        return send(p, n, sent);
    }
    Status recv_from(net::Endpoint& ep, void* p, Size cap, Size& got, uint32_t to) noexcept override {
        ep = net::Endpoint{127, 0, 0, 1, 123};
        return recv(p, cap, got, to);
    }
    Status listen(uint16_t port) noexcept override {
        if (!bind_supported_) return Status::NotSupported;
        port_ = port;
        bound_ = false;
        open_ = true;
        return Status::Ok;
    }
    Status listen_on(uint16_t port, const uint8_t addr[4]) noexcept override {
        if (!bind_supported_ || addr == nullptr) return Status::NotSupported;
        port_ = port;
        for (uint8_t i = 0u; i < 4u; ++i) bind_addr_[i] = addr[i];
        bound_ = true;
        open_ = true;
        return Status::Ok;
    }
    Status peer(net::Endpoint& out) const noexcept override {
        if (!peer_supported_) return Status::NotSupported;
        if (!open_) return Status::Unavailable;
        out = peer_;
        return Status::Ok;
    }
    Status accept(net::Socket*& out) noexcept override {
        if (!open_) return Status::Unavailable;
        out = this;
        return Status::Ok;
    }
    void close() noexcept override { open_ = false; }
    bool open() const noexcept override { return open_; }
    uint16_t port() const noexcept { return port_; }
    bool bound() const noexcept { return bound_; }
    const uint8_t* bind_addr() const noexcept { return bind_addr_; }
    void set_peer(const net::Endpoint& ep) noexcept { peer_ = ep; }
    void set_peer_supported(bool yes) noexcept { peer_supported_ = yes; }
    void set_bind_supported(bool yes) noexcept { bind_supported_ = yes; }
    void set_send_limit(Size n) noexcept { send_limit_ = n; }
    using SendHook = Status (*)(void* ctx, const uint8_t* data, Size len, Size& sent);
    void set_send_hook(SendHook hook, void* ctx) noexcept {
        send_hook_ = hook;
        send_hook_ctx_ = ctx;
    }

    Size tx_len() const noexcept { return tx_len_; }
    const uint8_t* tx() const noexcept { return tx_; }
    Size rx_len() const noexcept { return rx_len_; }
    void clear_tx() noexcept { tx_len_ = 0u; }
    uint32_t connect_advance_ms = 0u;
    uint32_t recv_advance_ms = 0u;

private:
    uint8_t rx_[4096]{};
    Size rx_len_ = 0u;
    Size rx_pos_ = 0u;
    uint8_t tx_[4096]{};
    Size tx_len_ = 0u;
    net::Endpoint ep_{};
    net::Endpoint peer_{};
    uint8_t bind_addr_[4]{};
    uint16_t port_ = 0u;
    bool open_ = false;
    bool eof_ = false;
    bool bound_ = false;
    bool peer_supported_ = true;
    bool bind_supported_ = true;
    Size send_limit_ = 0u;
    SendHook send_hook_ = nullptr;
    void* send_hook_ctx_ = nullptr;
};

class UdpScriptSocket final : public net::Socket {
public:
    struct Datagram {
        uint8_t data[512]{};
        Size len = 0u;
        net::Endpoint from{};
    };

    void reset() noexcept {
        q_len_ = q_pos_ = 0u;
        tx_len_ = 0u;
        open_ = false;
        on_send_ = nullptr;
        recv_timeout = 0u;
        recv_advance = false;
    }
    void set_from(const net::Endpoint& ep) noexcept { default_from_ = ep; }
    void push(const void* p, Size n) noexcept { push_from(p, n, default_from_); }
    void push_from(const void* p, Size n, const net::Endpoint& from) noexcept {
        if (q_len_ >= kQueue) return;
        const auto* b = static_cast<const uint8_t*>(p);
        const Size m = n < sizeof(q_[0].data) ? n : sizeof(q_[0].data);
        for (Size i = 0u; i < m; ++i) q_[q_len_].data[i] = b[i];
        q_[q_len_].len = m;
        q_[q_len_].from = from;
        ++q_len_;
    }
    void set_on_send(std::function<void(const uint8_t*, Size, UdpScriptSocket&)> fn) {
        on_send_ = std::move(fn);
    }
    Status connect(const net::Endpoint&, uint32_t) noexcept override {
        open_ = true;
        return Status::Ok;
    }
    Status send(const void* p, Size n, Size& sent) noexcept override {
        const auto* b = static_cast<const uint8_t*>(p);
        for (Size i = 0u; i < n && tx_len_ < sizeof(tx_); ++i) tx_[tx_len_++] = b[i];
        sent = n;
        open_ = true;
        return Status::Ok;
    }
    Status recv(void*, Size, Size& got, uint32_t) noexcept override {
        got = 0u;
        return open_ ? Status::Timeout : Status::Unavailable;
    }
    Status send_to(const net::Endpoint&, const void* p, Size n, Size& sent) noexcept override {
        open_ = true;
        if (tx_len_ + n > sizeof(tx_)) return Status::NoMemory;
        const Size off = tx_len_;
        const auto* b = static_cast<const uint8_t*>(p);
        for (Size i = 0u; i < n; ++i) tx_[tx_len_++] = b[i];
        sent = n;
        if (on_send_) on_send_(tx_ + off, n, *this);
        return Status::Ok;
    }
    Status recv_from(net::Endpoint& ep, void* p, Size cap, Size& got,
                     uint32_t timeout_ms) noexcept override {
        recv_timeout = timeout_ms;
        got = 0u;
        if (!open_) return Status::Unavailable;
        if (q_pos_ >= q_len_) {
            if (recv_advance) {
                for (uint32_t i = 0u; i < timeout_ms; ++i) config::OsTimer::TickIsr();
            }
            return Status::Timeout;
        }
        const Datagram& d = q_[q_pos_++];
        const Size m = d.len < cap ? d.len : cap;
        auto* out = static_cast<uint8_t*>(p);
        for (Size i = 0u; i < m; ++i) out[i] = d.data[i];
        got = m;
        ep = d.from;
        return Status::Ok;
    }
    Status listen(uint16_t) noexcept override { return Status::NotSupported; }
    Status accept(net::Socket*&) noexcept override { return Status::NotSupported; }
    void close() noexcept override { open_ = false; }
    bool open() const noexcept override { return open_; }
    Size tx_len() const noexcept { return tx_len_; }
    const uint8_t* tx() const noexcept { return tx_; }
    uint32_t recv_timeout = 0u;
    bool recv_advance = false;

private:
    static constexpr Size kQueue = 8u;
    Datagram q_[kQueue]{};
    Size q_len_ = 0u;
    Size q_pos_ = 0u;
    uint8_t tx_[4096]{};
    Size tx_len_ = 0u;
    net::Endpoint default_from_{127, 0, 0, 1, 123};
    std::function<void(const uint8_t*, Size, UdpScriptSocket&)> on_send_{};
    bool open_ = false;
};

class MockFactory final : public net::Factory {
public:
    Status create(net::Protocol proto, net::Socket*& out) noexcept override {
        if (proto == net::Protocol::Tcp) out = &tcp;
        else out = &udp;
        out->close();
        return Status::Ok;
    }
    Status resolve(const char* host, net::Endpoint& out) noexcept override {
        if (host == nullptr) return Status::InvalidArg;
        if (std::strcmp(host, "broker") == 0 || std::strcmp(host, "example.com") == 0 ||
            std::strcmp(host, "pool.ntp.org") == 0) {
            out.addr[0] = 127; out.addr[1] = 0; out.addr[2] = 0; out.addr[3] = 1;
            return Status::Ok;
        }
        uint8_t ip[4]{};
        if (net::parse_ipv4(host, ip)) {
            for (uint8_t i = 0; i < 4; ++i) out.addr[i] = ip[i];
            return Status::Ok;
        }
        return Status::NotFound;
    }
    ScriptSocket tcp;
    UdpScriptSocket udp;
};

void test_socket_ipv4() {
    std::puts("IPv4/URL:");
    uint8_t ip[4]{};
    check("parse 192.168.1.10", net::parse_ipv4("192.168.1.10", ip) &&
          ip[0] == 192 && ip[3] == 10);
    check("reject 256.1.1.1", !net::parse_ipv4("256.1.1.1", ip));
    net::http::Url u{};
    check("http url", net::http::parse_url("http://example.com/api?x=1", u) &&
          std::strcmp(u.host, "example.com") == 0 && u.port == 80u &&
          std::strcmp(u.path, "/api?x=1") == 0 && !u.tls);
    check("https is marked", net::http::parse_url("https://example.com/", u) && u.tls &&
          u.port == 443u);
}

bool contains(const uint8_t* p, Size n, const char* text) {
    const Size m = std::strlen(text);
    if (m == 0u || m > n) return false;
    for (Size i = 0u; i + m <= n; ++i) {
        if (std::memcmp(p + i, text, m) == 0) return true;
    }
    return false;
}

struct BusySendHook {
    ScriptSocket* sock = nullptr;
    Size activate_after = 0u;
    bool activated = false;
    Size partial_len = 0u;
    bool partial_sent = false;
    uint32_t busy_left = 0u;
    bool forever = false;
    uint32_t advance_ms = 0u;
};

Status busy_send_hook(void* raw, const uint8_t* data, Size len, Size& sent) noexcept {
    auto* h = static_cast<BusySendHook*>(raw);
    if (!h->activated) {
        if (h->sock->tx_len() < h->activate_after) {
            return h->sock->send_raw(data, len, sent);
        }
        h->activated = true;
    }
    if (h->partial_len != 0u && !h->partial_sent) {
        h->sock->set_send_limit(h->partial_len);
        h->partial_sent = true;
        return h->sock->send_raw(data, len, sent);
    }
    if (h->partial_sent && h->partial_len != 0u) h->sock->set_send_limit(0u);
    if (h->forever || h->busy_left > 0u) {
        if (!h->forever) --h->busy_left;
        for (uint32_t i = 0u; i < h->advance_ms; ++i) config::OsTimer::TickIsr();
        sent = 0u;
        return Status::Busy;
    }
    return h->sock->send_raw(data, len, sent);
}

void test_mqtt() {
    std::puts("MQTT:");
    MockFactory f;
    mqtt::Client<512> c;
    mqtt::Config cfg{};
    cfg.host = "broker";
    cfg.client_id = "mc-test";
    check("init", c.init(f, cfg) == Status::Ok);

    const uint8_t connack[] = {0x20, 0x02, 0x00, 0x00};
    f.tcp.push(connack, sizeof(connack));
    f.tcp.rx_len();
    check("connect", c.connect(100u) == Status::Ok);
    check("connected", c.connected());
    check("CONNECT header", f.tcp.tx_len() > 2u && f.tcp.tx()[0] == 0x10u);

    f.tcp.clear_tx();
    const char payload[] = "hello";
    check("publish qos0", c.publish("dev/temp", payload, 5u) == Status::Ok);
    check("PUBLISH type", f.tcp.tx_len() > 2u && (f.tcp.tx()[0] & 0xF0u) == 0x30u);
    uint8_t big_payload[768]{};
    f.tcp.clear_tx();
    check("publish size_t overflow rejected",
          c.publish("a/b", big_payload, ~Size{0} - 2u) == Status::NoMemory);
    check("publish over capacity rejected",
          c.publish("a/b", big_payload, 760u) == Status::NoMemory);

    f.tcp.clear_tx();
    const uint8_t suback[] = {0x90, 0x03, 0x00, 0x01, 0x00};
    f.tcp.push(suback, sizeof(suback));
    check("subscribe", c.subscribe("dev/#") == Status::Ok);

    // SUBACK: чужой packet id и код возврата не принимаются за успех.
    const uint8_t suback_bad_id[] = {0x90, 0x03, 0x00, 0x7F, 0x00};
    f.tcp.push(suback_bad_id, sizeof(suback_bad_id));
    check("SUBACK wrong id rejected", c.subscribe("dev/#", 0u, 100u) == Status::Timeout);

    const uint8_t suback_fail[] = {0x90, 0x03, 0x00, 0x03, 0x80};
    f.tcp.push(suback_fail, sizeof(suback_fail));
    check("SUBACK failure code rejected",
          c.subscribe("dev/#", 0u, 100u) == Status::PermissionDenied);

    const uint8_t suback_bad_code[] = {0x90, 0x03, 0x00, 0x04, 0x03};
    f.tcp.push(suback_bad_code, sizeof(suback_bad_code));
    check("SUBACK invalid code rejected",
          c.subscribe("dev/#", 0u, 100u) == Status::Corruption);

    // Более 8 посторонних пакетов не должны обрывать ожидание SUBACK.
    const uint16_t wide_id = static_cast<uint16_t>(c.packet_id() + 1u);
    for (uint8_t i = 0u; i < 10u; ++i) {
        const uint8_t noise[] = {0xD0, 0x00};
        f.tcp.push(noise, sizeof(noise));
    }
    const uint8_t suback_late[] = {0x90, 0x03, static_cast<uint8_t>(wide_id >> 8),
                                   static_cast<uint8_t>(wide_id), 0x00};
    f.tcp.push(suback_late, sizeof(suback_late));
    check("SUBACK after >8 packets", c.subscribe("dev/#", 0u, 100u) == Status::Ok);

    struct Ctx { int count; char topic[32]; char body[16]; Size len; } ctx{};
    c.set_callback([](void* p, const mqtt::Message& m) {
        auto* x = static_cast<Ctx*>(p);
        ++x->count;
        Size i = 0u;
        while (m.topic[i] != '\0' && i + 1u < sizeof(x->topic)) { x->topic[i] = m.topic[i]; ++i; }
        x->topic[i] = '\0';
        for (Size k = 0u; k < m.len && k + 1u < sizeof(x->body); ++k) x->body[k] = static_cast<char>(m.payload[k]);
        x->len = m.len;
    }, &ctx);

    // PUBLISH QoS0, topic "dev/x", payload "42".
    const uint8_t pub[] = {0x30, 0x09, 0x00, 0x05, 'd', 'e', 'v', '/', 'x', '4', '2'};
    f.tcp.push(pub, sizeof(pub));
    check("poll publish", c.poll(100u) == Status::Ok);
    check("message count", ctx.count == 1);
    check("topic", std::strcmp(ctx.topic, "dev/x") == 0);
    check("payload", ctx.len == 2u && ctx.body[0] == '4' && ctx.body[1] == '2');

    f.tcp.clear_tx();
    for (uint8_t i = 0u; i < 9u; ++i) {
        const uint8_t noise[] = {0x90, 0x03, 0x00, 0x01, 0x00};
        f.tcp.push(noise, sizeof(noise));
    }
    const uint8_t pingresp[] = {0xD0, 0x00};
    f.tcp.push(pingresp, sizeof(pingresp));
    check("ping", c.ping(100u) == Status::Ok);

    // QoS2 publish: PUBREC -> PUBREL -> PUBCOMP.
    f.tcp.clear_tx();
    const uint16_t qid = static_cast<uint16_t>(c.packet_id() + 1u);
    const uint8_t qos2ack[] = {0x50, 0x02, static_cast<uint8_t>(qid >> 8),
                               static_cast<uint8_t>(qid), 0x70, 0x02,
                               static_cast<uint8_t>(qid >> 8),
                               static_cast<uint8_t>(qid)};
    f.tcp.push(qos2ack, sizeof(qos2ack));
    check("publish qos2", c.publish("dev/q2", "xy", 2u, 2u, false, 100u) == Status::Ok);
    check("QoS2 packets", f.tcp.tx_len() >= 2u && (f.tcp.tx()[0] & 0xF0u) == 0x30u);

    // Входящий QoS2 не отдаётся до PUBREL; повтор того же id подтверждается без затирания.
    ctx.count = 0;
    f.tcp.clear_tx();
    const uint8_t q2pub[] = {0x34, 0x0B, 0x00, 0x05, 'd','e','v','/','x',
                             0x00, 0x07, '4','2'};
    f.tcp.push(q2pub, sizeof(q2pub));
    check("incoming qos2 stored", c.poll(100u) == Status::Ok && ctx.count == 0);
    check("incoming qos2 PUBREC", f.tcp.tx_len() == 4u && f.tcp.tx()[0] == 0x50u &&
                                      f.tcp.tx()[2] == 0x00u && f.tcp.tx()[3] == 0x07u);

    const uint8_t q2pub_b[] = {0x34, 0x0B, 0x00, 0x05, 'd','e','v','/','y',
                               0x00, 0x08, 'X','Y'};
    f.tcp.push(q2pub_b, sizeof(q2pub_b));
    check("second qos2 stored", c.poll(100u) == Status::Ok && ctx.count == 0);
    check("second qos2 PUBREC", f.tcp.tx_len() == 8u && f.tcp.tx()[4] == 0x50u &&
                                      f.tcp.tx()[6] == 0x00u && f.tcp.tx()[7] == 0x08u);

    const uint8_t q2dup[] = {0x3C, 0x0B, 0x00, 0x05, 'd','e','v','/','x',
                             0x00, 0x07, '4','2'};
    f.tcp.push(q2dup, sizeof(q2dup));
    check("duplicate qos2 re-acked", c.poll(100u) == Status::Ok && f.tcp.tx_len() == 12u);

    // QoS1 между PUBLISH и PUBREL не затирает ожидающий QoS2.
    const uint8_t q1pub[] = {0x32, 0x0A, 0x00, 0x05, 'd','e','v','/','z',
                             0x00, 0x0C, 'C'};
    f.tcp.push(q1pub, sizeof(q1pub));
    check("qos1 during pending qos2", c.poll(100u) == Status::Ok && ctx.count == 1);

    const uint8_t q2rel[] = {0x62, 0x02, 0x00, 0x07};
    f.tcp.push(q2rel, sizeof(q2rel));
    check("incoming qos2 released",
          c.poll(100u) == Status::Ok && ctx.count == 2 && std::strcmp(ctx.topic, "dev/x") == 0);
    check("qos2 payload intact", ctx.len == 2u && ctx.body[0] == '4' && ctx.body[1] == '2');

    const uint8_t q2rel_b[] = {0x62, 0x02, 0x00, 0x08};
    f.tcp.push(q2rel_b, sizeof(q2rel_b));
    check("second incoming qos2 released",
          c.poll(100u) == Status::Ok && ctx.count == 3 &&
          std::strcmp(ctx.topic, "dev/y") == 0);
    check("second qos2 payload intact", ctx.len == 2u && ctx.body[0] == 'X' && ctx.body[1] == 'Y');

    // QoS=3 зарезервирован: пакет отвергается до callback.
    ctx.count = 0;
    const uint8_t q3pub[] = {0x36, 0x0B, 0x00, 0x05, 'd','e','v','/','x',
                             0x00, 0x09, '4','2'};
    f.tcp.push(q3pub, sizeof(q3pub));
    check("QoS=3 rejected", c.poll(100u) == Status::Corruption && ctx.count == 0);

    // Пакет больше буфера: тело вычитывается, следующий разбирается с правильной границы.
    f.tcp.clear_tx();
    const uint8_t big_hdr[] = {0x30, 0xD8, 0x04};   // remaining length = 600 > 512
    f.tcp.push(big_hdr, sizeof(big_hdr));
    const uint8_t big_body[600]{};
    f.tcp.push(big_body, sizeof(big_body));
    const uint8_t pingresp2[] = {0xD0, 0x00};
    f.tcp.push(pingresp2, sizeof(pingresp2));
    check("oversized packet rejected", c.poll(100u) == Status::NoMemory && c.connected());
    check("stream aligned after oversized packet",
          c.poll(100u) == Status::Ok && c.connected());

    // Таймаут до первого байта пакета — не ошибка потока; посреди пакета —
    // поток грязный, соединение закрывается, следующий poll переподключается.
    check("clean timeout keeps connection",
          c.poll(10u) == Status::Timeout && c.connected());
    const uint8_t partial_hdr[] = {0x30};
    f.tcp.push(partial_hdr, sizeof(partial_hdr));
    check("timeout mid-header closes stream",
          c.poll(100u) == Status::Timeout && !c.connected());
    f.tcp.clear_tx();
    f.tcp.push(connack, sizeof(connack));
    check("reconnect after partial header",
          c.reconnect(100u) == Status::Ok && c.connected());
    const uint8_t partial_body[] = {0x30, 0x05, 'a', 'b'};
    f.tcp.push(partial_body, sizeof(partial_body));
    check("timeout mid-body closes stream",
          c.poll(100u) == Status::Timeout && !c.connected());
    f.tcp.clear_tx();
    f.tcp.push(connack, sizeof(connack));
    check("reconnect after partial body",
          c.reconnect(100u) == Status::Ok && c.connected());

    // LWT: будет в CONNECT и не потеряется.
    MockFactory f2;
    mqtt::Client<512> c2;
    mqtt::Config cfg2{};
    cfg2.host = "broker";
    cfg2.client_id = "mc-will";
    cfg2.will_topic = "last/will";
    cfg2.will_payload = "bye";
    cfg2.will_len = 3u;
    cfg2.will_qos = 2u;
    cfg2.will_retain = true;
    f2.tcp.push(connack, sizeof(connack));
    check("LWT init", c2.init(f2, cfg2) == Status::Ok);
    check("LWT connect", c2.connect(100u) == Status::Ok);
    check("LWT topic in CONNECT", contains(f2.tcp.tx(), f2.tcp.tx_len(), "last/will"));
    check("LWT payload in CONNECT", contains(f2.tcp.tx(), f2.tcp.tx_len(), "bye"));
    c2.close();

    // Reconnect после close.
    f.tcp.clear_tx();
    f.tcp.push(connack, sizeof(connack));
    check("reconnect", c.reconnect(100u) == Status::Ok && c.connected());
    check("reconnect sends CONNECT", f.tcp.tx_len() > 2u && f.tcp.tx()[0] == 0x10u);
    check("disconnect sends DISCONNECT", c.disconnect(100u) == Status::Ok && !c.connected());
    config::OsTimer::Config tc{};
    tc.min_tick_ms = 1; tc.max_tick_ms = 1000; tc.default_tick_ms = 1;
    check("MQTT timer init", config::OsTimer::Init(tc) == Status::Ok);
    check("MQTT timer start", config::OsTimer::Start() == Status::Ok);
    f.tcp.clear_tx();
    check("disconnect disables auto-reconnect",
          c.poll(100u) == Status::Unavailable && f.tcp.tx_len() == 0u);

    // 2.3.3: Busy при отправке — не ошибка; пакет не дублируется и не обрезается.
    {
        MockFactory fb;
        mqtt::Client<512> cb;
        mqtt::Config cfgb{};
        cfgb.host = "broker";
        cfgb.client_id = "mc-busy";
        check("Busy init", cb.init(fb, cfgb) == Status::Ok);
        fb.tcp.push(connack, sizeof(connack));
        check("Busy connect", cb.connect(100u) == Status::Ok);
        const uint8_t expected[] = {0x30, 0x0A, 0x00, 0x05, 'd','e','v','/','t',
                                    'a','b','c'};

        fb.tcp.clear_tx();
        BusySendHook busy{};
        busy.sock = &fb.tcp;
        busy.busy_left = 2u;
        fb.tcp.set_send_hook(busy_send_hook, &busy);
        check("publish retries Busy", cb.publish("dev/t", "abc", 3u, 0u, false, 50u) ==
                                          Status::Ok);
        check("Busy retry sends full packet once",
              fb.tcp.tx_len() == sizeof(expected) &&
              std::memcmp(fb.tcp.tx(), expected, sizeof(expected)) == 0);

        fb.tcp.clear_tx();
        BusySendHook partial{};
        partial.sock = &fb.tcp;
        partial.partial_len = 3u;
        partial.busy_left = 2u;
        fb.tcp.set_send_hook(busy_send_hook, &partial);
        check("publish survives Busy after partial send",
              cb.publish("dev/t", "abc", 3u, 0u, false, 50u) == Status::Ok);
        check("partial send + Busy retry keeps packet intact",
              fb.tcp.tx_len() == sizeof(expected) &&
              std::memcmp(fb.tcp.tx(), expected, sizeof(expected)) == 0);

        // PUBACK на входящий QoS1 тоже переживает Busy/частичную отправку.
        fb.tcp.clear_tx();
        BusySendHook ack{};
        ack.sock = &fb.tcp;
        ack.partial_len = 2u;
        ack.busy_left = 3u;
        fb.tcp.set_send_hook(busy_send_hook, &ack);
        const uint8_t q1busy[] = {0x32, 0x08, 0x00, 0x03, 'a','/','b', 0x00, 0x01, 'z'};
        fb.tcp.push(q1busy, sizeof(q1busy));
        check("poll QoS1 with Busy ACK", cb.poll(100u) == Status::Ok);
        const uint8_t puback[] = {0x40, 0x02, 0x00, 0x01};
        check("QoS1 PUBACK survives Busy",
              fb.tcp.tx_len() == sizeof(puback) &&
              std::memcmp(fb.tcp.tx(), puback, sizeof(puback)) == 0);

        // Исчерпание дедлайна: соединение закрыто, публикация не отчиталась успехом.
        fb.tcp.clear_tx();
        BusySendHook stuck{};
        stuck.sock = &fb.tcp;
        stuck.forever = true;
        stuck.advance_ms = 1u;
        fb.tcp.set_send_hook(busy_send_hook, &stuck);
        check("Busy until deadline fails publish",
              cb.publish("dev/t", "abc", 3u, 0u, false, 5u) == Status::Timeout);
        check("Busy exhaustion closes MQTT connection", !cb.connected());
        fb.tcp.set_send_hook(nullptr, nullptr);
        fb.tcp.clear_tx();
        fb.tcp.push(connack, sizeof(connack));
        check("reconnect after Busy exhaustion",
              cb.reconnect(100u) == Status::Ok && cb.connected());
    }
    check("MQTT timer stop", config::OsTimer::Stop() == Status::Ok);
}

class FakeTlsSession final : public TlsSession {
public:
    Status start(Socket&, const Endpoint&, const char* host,
                 const TlsConfig&, uint32_t timeout_ms) noexcept override {
        host_seen = host != nullptr;
        Size n = 0u;
        if (host != nullptr) {
            while (host[n] != '\0' && n + 1u < sizeof(host_name)) {
                host_name[n] = host[n];
                ++n;
            }
        }
        host_name[n] = '\0';
        timeout_seen = timeout_ms;
        if (on_start != nullptr) on_start(on_start_ctx);
        if (start_status != Status::Ok) {
            active = false;
            return start_status;
        }
        active = true;
        return Status::Ok;
    }
    Status send(const void* data, Size len, Size& sent) noexcept override {
        if (!active) return Status::Unavailable;
        if (send_status != Status::Ok) {
            sent = 7u;
            return send_status;
        }
        sent = len;
        last_len = len;
        if (data != nullptr && len > 0u) last_byte = static_cast<const uint8_t*>(data)[len - 1u];
        return Status::Ok;
    }
    Status recv(void* data, Size cap, Size& got, uint32_t timeout_ms) noexcept override {
        recv_timeout_seen = timeout_ms;
        if (!active) return Status::Unavailable;
        if (recv_status != Status::Ok) {
            got = 7u;
            return recv_status;
        }
        static const char kReply[] = "tls";
        Size n = sizeof(kReply) - 1u;
        if (n > cap) n = cap;
        for (Size i = 0u; i < n; ++i) static_cast<uint8_t*>(data)[i] = static_cast<uint8_t>(kReply[i]);
        got = n;
        return Status::Ok;
    }
    void close() noexcept override { active = false; }

    bool active = false;
    bool host_seen = false;
    void (*on_start)(void*) = nullptr;
    void* on_start_ctx = nullptr;
    char host_name[64]{};
    uint32_t timeout_seen = 0u;
    uint32_t recv_timeout_seen = 0xFFFFFFFFu;
    Status start_status = Status::Ok;
    Status send_status = Status::Ok;
    Status recv_status = Status::Ok;
    Size last_len = 0u;
    uint8_t last_byte = 0u;
};

class FakeTlsProvider final : public TlsProvider {
public:
    static constexpr Size kMax = 4u;
    Status create(TlsSession*& out) noexcept override {
        for (Size i = 0u; i < kMax; ++i) {
            if (!used[i]) {
                used[i] = true;
                out = &sessions[i];
                return Status::Ok;
            }
        }
        out = nullptr;
        return Status::NoMemory;
    }
    void release(TlsSession* s) noexcept override {
        for (Size i = 0u; i < kMax; ++i) {
            if (&sessions[i] == s) {
                used[i] = false;
                sessions[i].close();
                return;
            }
        }
    }
    bool any_used() const noexcept {
        for (Size i = 0u; i < kMax; ++i) if (used[i]) return true;
        return false;
    }
    FakeTlsSession sessions[kMax];
    bool used[kMax]{};
};

class TlsBaseFactory final : public net::Factory {
public:
    static constexpr Size kMax = 4u;
    Status create(net::Protocol proto, net::Socket*& out) noexcept override {
        if (proto != net::Protocol::Tcp) return Status::NotSupported;
        for (Size i = 0u; i < kMax; ++i) {
            if (!sockets[i].open()) {
                out = &sockets[i];
                return Status::Ok;
            }
        }
        out = nullptr;
        return Status::NoMemory;
    }
    Status resolve(const char* host, net::Endpoint& out) noexcept override {
        if (host == nullptr || host[0] == '\0') return Status::InvalidArg;
        if (fail_host != nullptr && std::strcmp(host, fail_host) == 0) {
            return Status::NotFound;
        }
        out.addr[0] = 127; out.addr[1] = 0; out.addr[2] = 0;
        out.addr[3] = (distinct_hosts && std::strcmp(host, "b.example") == 0) ? 2u : 1u;
        return Status::Ok;
    }
    const char* fail_host = nullptr;
    bool distinct_hosts = false;
    ScriptSocket sockets[kMax];
};

void test_tls_layer() {
    std::puts("TLS layer:");
    MockFactory f;
    FakeTlsProvider provider;
    TlsFactoryT<2> tls(f, provider);
    TlsConfig cfg{};
    cfg.verify = true;
    tls.set_config(cfg);

    Endpoint ep{};
    check("TLS resolve", tls.resolve("broker", ep) == Status::Ok && ep.port == 0u);
    Socket* s = nullptr;
    check("TLS create", tls.create(Protocol::Tcp, s) == Status::Ok && s != nullptr);
    check("TLS UDP rejected", tls.create(Protocol::Udp, s) == Status::NotSupported);
    Size zsent = 9u;
    uint8_t zbuf[2]{};
    Size zgot = 9u;
    check("TLS send unconnected zeroes sent",
          s != nullptr && s->send("abc", 3u, zsent) == Status::Unavailable && zsent == 0u);
    check("TLS recv unconnected zeroes received",
          s != nullptr && s->recv(zbuf, sizeof(zbuf), zgot, 0u) == Status::Unavailable &&
          zgot == 0u);
    check("TLS connect", s != nullptr && s->connect(ep, 100u) == Status::Ok);
    Size sent = 0u;
    check("TLS send", s != nullptr && s->send("abc", 3u, sent) == Status::Ok && sent == 3u);
    uint8_t buf[8]{};
    Size got = 0u;
    check("TLS recv", s != nullptr && s->recv(buf, sizeof(buf), got, 100u) == Status::Ok &&
          got == 3u && buf[0] == 't' && buf[2] == 's');
    provider.sessions[0].recv_timeout_seen = 0xFFFFFFFFu;
    check("TLS recv forwards timeout=0",
          s != nullptr && provider.sessions[0].recv_timeout_seen == 0xFFFFFFFFu &&
          s->recv(zbuf, sizeof(zbuf), zgot, 0u) == Status::Ok &&
          provider.sessions[0].recv_timeout_seen == 0u);
    provider.sessions[0].send_status = Status::Busy;
    zsent = 9u;
    check("TLS send error zeroes sent",
          s != nullptr && s->send("abc", 3u, zsent) == Status::Busy && zsent == 0u);
    provider.sessions[0].send_status = Status::Ok;
    provider.sessions[0].recv_status = Status::Timeout;
    zgot = 9u;
    check("TLS recv error zeroes received",
          s != nullptr && s->recv(zbuf, sizeof(zbuf), zgot, 100u) == Status::Timeout &&
          zgot == 0u);
    provider.sessions[0].recv_status = Status::Ok;
    s->close();
    check("TLS released", !provider.any_used());
}

void test_tls_slots_and_hosts() {
    std::puts("TLS slots/hostnames:");
    {
        TlsBaseFactory base;
        FakeTlsProvider provider;
        TlsFactoryT<2> tls(base, provider);
        Endpoint ep{};
        ep.port = 443u;
        Socket* a = nullptr;
        Socket* b = nullptr;
        Socket* c = nullptr;
        char host[32]{};
        std::strcpy(host, "a.example");
        check("create A", tls.create(Protocol::Tcp, a) == Status::Ok && a != nullptr);
        check("create B while A busy", tls.create(Protocol::Tcp, b) == Status::Ok &&
              b != nullptr && b != a);
        check("third create rejected", tls.create(Protocol::Tcp, c) == Status::NoMemory &&
              c == nullptr);
        check("resolve a", tls.resolve(host, ep) == Status::Ok);
        host[0] = 'z';
        check("resolve b", tls.resolve("b.example", ep) == Status::Ok);
        check("connect A", a != nullptr && a->connect(ep, 100u) == Status::Ok);
        check("connect B", b != nullptr && b->connect(ep, 100u) == Status::Ok);
        check("hostname A", std::strcmp(provider.sessions[0].host_name, "a.example") == 0);
        check("hostname B", std::strcmp(provider.sessions[1].host_name, "b.example") == 0);
        a->close();
        b->close();
        check("sessions released", !provider.any_used());
        Socket* again = nullptr;
        check("slot reusable after close", tls.create(Protocol::Tcp, again) == Status::Ok &&
              again == a);
        if (again != nullptr) again->close();
    }
    {
        TlsBaseFactory base;
        FakeTlsProvider provider;
        TlsFactoryT<2> tls(base, provider);
        Endpoint ep{};
        ep.port = 443u;
        Socket* a = nullptr;
        Socket* b = nullptr;
        check("resolve a before create", tls.resolve("a.example", ep) == Status::Ok);
        check("create A after resolve", tls.create(Protocol::Tcp, a) == Status::Ok && a != nullptr);
        check("resolve b before create", tls.resolve("b.example", ep) == Status::Ok);
        check("create B after resolve", tls.create(Protocol::Tcp, b) == Status::Ok &&
              b != nullptr && b != a);
        check("connect A", a != nullptr && a->connect(ep, 100u) == Status::Ok);
        check("connect B", b != nullptr && b->connect(ep, 100u) == Status::Ok);
        check("hostname A", std::strcmp(provider.sessions[0].host_name, "a.example") == 0);
        check("hostname B", std::strcmp(provider.sessions[1].host_name, "b.example") == 0);
        a->close();
        b->close();
    }
    {
        TlsBaseFactory base;
        FakeTlsProvider provider;
        TlsFactoryT<2> tls(base, provider);
        Endpoint ep{};
        ep.port = 443u;
        Socket* a = nullptr;
        check("create A", tls.create(Protocol::Tcp, a) == Status::Ok && a != nullptr);
        check("resolve A", tls.resolve("during.example", ep) == Status::Ok);
        struct ReuseCtx {
            TlsFactoryT<2>* tls = nullptr;
            Socket* b = nullptr;
            Socket* c = nullptr;
            Status create_b = Status::NoMemory;
            Status create_c = Status::Ok;
        } ctx{};
        ctx.tls = &tls;
        provider.sessions[0].on_start = [](void* p) {
            auto* c = static_cast<ReuseCtx*>(p);
            c->create_b = c->tls->create(Protocol::Tcp, c->b);
            c->create_c = c->tls->create(Protocol::Tcp, c->c);
        };
        provider.sessions[0].on_start_ctx = &ctx;
        check("connect A", a->connect(ep, 100u) == Status::Ok);
        check("connecting slot not reused", ctx.create_b == Status::Ok &&
              ctx.b != nullptr && ctx.b != a);
        check("third slot busy", ctx.create_c == Status::NoMemory && ctx.c == nullptr);
        a->close();
        if (ctx.b != nullptr) ctx.b->close();
        check("sessions released", !provider.any_used());
    }
    // Обратный порядок resolve: привязка идёт по Endpoint, а не по номеру слота.
    {
        TlsBaseFactory base;
        base.distinct_hosts = true;
        FakeTlsProvider provider;
        TlsFactoryT<2> tls(base, provider);
        Endpoint ep_a{};
        Endpoint ep_b{};
        ep_a.port = 443u;
        ep_b.port = 443u;
        Socket* a = nullptr;
        Socket* b = nullptr;
        check("reverse create A", tls.create(Protocol::Tcp, a) == Status::Ok && a != nullptr);
        check("reverse create B", tls.create(Protocol::Tcp, b) == Status::Ok &&
              b != nullptr && b != a);
        check("resolve B first", tls.resolve("b.example", ep_b) == Status::Ok &&
              ep_b.addr[3] == 2u);
        check("resolve A second", tls.resolve("a.example", ep_a) == Status::Ok &&
              ep_a.addr[3] == 1u);
        check("connect A reverse", a != nullptr && a->connect(ep_a, 100u) == Status::Ok);
        check("connect B reverse", b != nullptr && b->connect(ep_b, 100u) == Status::Ok);
        check("reverse hostname A", std::strcmp(provider.sessions[0].host_name, "a.example") == 0);
        check("reverse hostname B", std::strcmp(provider.sessions[1].host_name, "b.example") == 0);
        a->close();
        b->close();
    }
    // Неудачный resolve не должен оставлять «висящий» hostname ни в слоте,
    // ни в очереди для следующего create.
    {
        TlsBaseFactory base;
        base.fail_host = "bad.example";
        FakeTlsProvider provider;
        TlsFactoryT<2> tls(base, provider);
        TlsConfig no_verify{};
        no_verify.verify = false;
        tls.set_config(no_verify);
        Endpoint ep{};
        ep.port = 443u;
        Socket* a = nullptr;
        Socket* check_slot = nullptr;
        check("failed-resolve create A", tls.create(Protocol::Tcp, a) == Status::Ok &&
              a != nullptr);
        check("failed resolve", tls.resolve("bad.example", ep) == Status::NotFound);
        check("connect after failed resolve", a != nullptr &&
              a->connect(ep, 100u) == Status::Ok);
        check("failed resolve not bound", !provider.sessions[0].host_seen &&
              provider.sessions[0].host_name[0] == '\0');
        a->close();

        // Оба слота заняты, resolve падает, затем слот освобождается и
        // создаётся новый сокет — старый host не должен «переползти».
        check("failed-pending create A", tls.create(Protocol::Tcp, a) == Status::Ok);
        check("failed-pending create B", tls.create(Protocol::Tcp, check_slot) == Status::Ok &&
              check_slot != nullptr);
        check("failed pending resolve", tls.resolve("bad.example", ep) == Status::NotFound);
        a->close();
        Socket* c = nullptr;
        check("failed-pending create C", tls.create(Protocol::Tcp, c) == Status::Ok &&
              c != nullptr);
        Endpoint remote{};
        remote.port = 443u;
        check("connect C after failed pending", c != nullptr &&
              c->connect(remote, 100u) == Status::Ok);
        check("failed pending not bound", !provider.sessions[0].host_seen &&
              provider.sessions[0].host_name[0] == '\0');
        c->close();
        check_slot->close();
    }
    // Без hostname TLS-слой не должен получать пустую строку.
    {
        TlsBaseFactory base;
        FakeTlsProvider provider;
        TlsFactoryT<2> tls(base, provider);
        TlsConfig no_verify{};
        no_verify.verify = false;
        tls.set_config(no_verify);
        Endpoint remote{};
        remote.port = 443u;
        Socket* s = nullptr;
        check("no-host create", tls.create(Protocol::Tcp, s) == Status::Ok && s != nullptr);
        check("no-host connect", s != nullptr && s->connect(remote, 100u) == Status::Ok);
        check("null hostname not passed as empty string",
              !provider.sessions[0].host_seen && provider.sessions[0].host_name[0] == '\0');
        s->close();
    }
    // verify=true без имени хоста — ошибка до выхода в сеть.
    {
        TlsBaseFactory base;
        FakeTlsProvider provider;
        TlsFactoryT<2> tls(base, provider);
        Endpoint remote{};
        remote.port = 443u;
        Socket* s = nullptr;
        check("verify-no-host create", tls.create(Protocol::Tcp, s) == Status::Ok && s != nullptr);
        check("verify-no-host rejected", s != nullptr &&
              s->connect(remote, 100u) == Status::InvalidArg);
        check("verify-no-host no handshake", !provider.any_used() && !s->open());
        s->close();
    }
    // Имя хоста — часть сессии сокета: неудачный handshake и повторный
    // connect() без resolve() его не теряют, close() освобождает привязку.
    {
        TlsBaseFactory base;
        FakeTlsProvider provider;
        TlsFactoryT<2> tls(base, provider);
        TlsConfig cfg{};
        cfg.verify = true;
        tls.set_config(cfg);
        Endpoint ep{};
        ep.port = 443u;
        Socket* a = nullptr;
        check("retry resolve", tls.resolve("retry.example", ep) == Status::Ok);
        check("retry create", tls.create(Protocol::Tcp, a) == Status::Ok && a != nullptr);
        provider.sessions[0].start_status = Status::Aborted;
        check("failed handshake reported", a != nullptr &&
              a->connect(ep, 100u) == Status::Aborted);
        check("failed handshake closed raw", a != nullptr && !a->open());
        check("failed handshake had hostname",
              provider.sessions[0].host_seen &&
              std::strcmp(provider.sessions[0].host_name, "retry.example") == 0);
        provider.sessions[0].start_status = Status::Ok;
        check("retry connect without resolve", a != nullptr &&
              a->connect(ep, 100u) == Status::Ok);
        check("retry keeps hostname",
              provider.sessions[0].host_seen &&
              std::strcmp(provider.sessions[0].host_name, "retry.example") == 0);
        a->close();
        Socket* b = nullptr;
        check("after close create B", tls.create(Protocol::Tcp, b) == Status::Ok && b != nullptr);
        check("close releases hostname binding", b != nullptr &&
              b->connect(ep, 100u) == Status::InvalidArg);
        b->close();
    }
    // Два endpoint с одним адресом и разными именами не путаются, даже если
    // первый handshake не удался: привязка закреплена за сокетом.
    {
        TlsBaseFactory base;
        FakeTlsProvider provider;
        TlsFactoryT<2> tls(base, provider);
        TlsConfig cfg{};
        cfg.verify = true;
        tls.set_config(cfg);
        Endpoint ep{};
        ep.port = 443u;
        Socket* a = nullptr;
        Socket* b = nullptr;
        check("two-names create A", tls.create(Protocol::Tcp, a) == Status::Ok && a != nullptr);
        check("two-names create B", tls.create(Protocol::Tcp, b) == Status::Ok && b != nullptr);
        check("two-names resolve A", tls.resolve("a.example", ep) == Status::Ok);
        check("two-names resolve B", tls.resolve("b.example", ep) == Status::Ok);
        provider.sessions[0].start_status = Status::Aborted;
        check("two-names A fails", a != nullptr && a->connect(ep, 100u) == Status::Aborted);
        provider.sessions[0].start_status = Status::Ok;
        check("two-names B connects", b != nullptr && b->connect(ep, 100u) == Status::Ok);
        check("two-names B got its name",
              std::strcmp(provider.sessions[0].host_name, "b.example") == 0);
        check("two-names A retries", a != nullptr && a->connect(ep, 100u) == Status::Ok);
        check("two-names A kept its name",
              std::strcmp(provider.sessions[1].host_name, "a.example") == 0);
        a->close();
        b->close();
    }
    {
        TlsBaseFactory base;
        FakeTlsProvider provider;
        TlsSocket sock;
        TlsConfig cfg{};
        cfg.verify = false;
        Endpoint remote{};
        remote.port = 443u;
        check("empty-host begin", sock.begin(base, provider, "", cfg) == Status::Ok);
        check("empty-host connect", sock.connect(remote, 100u) == Status::Ok);
        check("empty hostname not passed as empty string",
              !provider.sessions[0].host_seen && provider.sessions[0].host_name[0] == '\0');
        sock.close();
    }
    {
        TlsBaseFactory base;
        FakeTlsProvider provider;
        TlsSocket sock;
        TlsConfig cfg{};
        cfg.verify = true;
        Endpoint remote{};
        remote.port = 443u;
        check("empty-host verify begin", sock.begin(base, provider, "", cfg) == Status::Ok);
        check("empty-host verify rejected", sock.connect(remote, 100u) == Status::InvalidArg);
        check("empty-host verify no handshake", !provider.any_used());
        sock.close();
    }
    {
        TlsBaseFactory base;
        FakeTlsProvider provider;
        TlsSocket sock;
        TlsConfig cfg{};
        cfg.verify = true;
        Endpoint remote{};
        remote.port = 443u;
        check("explicit-host begin",
              sock.begin(base, provider, "explicit.example", cfg) == Status::Ok);
        check("explicit-host connect", sock.connect(remote, 100u) == Status::Ok);
        check("explicit-host passed",
              provider.sessions[0].host_seen &&
              std::strcmp(provider.sessions[0].host_name, "explicit.example") == 0);
        sock.close();
    }
}

void test_tls_deadline() {
    std::puts("TLS deadline:");
    config::OsTimer::Config tc{};
    tc.min_tick_ms = 1; tc.max_tick_ms = 1000; tc.default_tick_ms = 1;
    check("timer init", config::OsTimer::Init(tc) == Status::Ok);
    check("timer start", config::OsTimer::Start() == Status::Ok);
    {
        TlsBaseFactory base;
        FakeTlsProvider provider;
        TlsFactoryT<2> tls(base, provider);
        Endpoint ep{};
        ep.port = 443u;
        Socket* s = nullptr;
        check("create 80/100", tls.create(Protocol::Tcp, s) == Status::Ok && s != nullptr);
        check("resolve 80/100", tls.resolve("slow.example", ep) == Status::Ok);
        base.sockets[0].connect_advance_ms = 80u;
        check("connect 80/100", s != nullptr && s->connect(ep, 100u) == Status::Ok);
        check("handshake got remaining 20", provider.sessions[0].timeout_seen == 20u);
        if (s != nullptr) s->close();
    }
    {
        TlsBaseFactory base;
        FakeTlsProvider provider;
        TlsFactoryT<2> tls(base, provider);
        Endpoint ep{};
        ep.port = 443u;
        Socket* s = nullptr;
        check("create 100/100", tls.create(Protocol::Tcp, s) == Status::Ok && s != nullptr);
        check("resolve 100/100", tls.resolve("slow.example", ep) == Status::Ok);
        base.sockets[0].connect_advance_ms = 100u;
        check("connect 100/100 timeout", s != nullptr &&
              s->connect(ep, 100u) == Status::Timeout);
        check("TLS not started after deadline", !provider.any_used());
        if (s != nullptr) s->close();
    }
    {
        TlsBaseFactory base;
        FakeTlsProvider provider;
        TlsFactoryT<2> tls(base, provider);
        Endpoint ep{};
        ep.port = 443u;
        Socket* s = nullptr;
        check("create 30+70", tls.create(Protocol::Tcp, s) == Status::Ok && s != nullptr);
        check("resolve 30+70", tls.resolve("slow.example", ep) == Status::Ok);
        base.sockets[0].connect_advance_ms = 30u;
        struct StartDelay {
            uint32_t ms = 0u;
        } delay{70u};
        provider.sessions[0].on_start = [](void* p) {
            auto* d = static_cast<StartDelay*>(p);
            for (uint32_t i = 0u; i < d->ms; ++i) config::OsTimer::TickIsr();
        };
        provider.sessions[0].on_start_ctx = &delay;
        check("connect 30+70 timeout", s != nullptr &&
              s->connect(ep, 100u) == Status::Timeout);
        check("handshake got 70", provider.sessions[0].timeout_seen == 70u);
        check("TLS released after timeout", !provider.any_used());
        if (s != nullptr) s->close();
    }
    check("timer stop", config::OsTimer::Stop() == Status::Ok);
}

// NVS-заглушка с большим значением: MockNvs ограничен 32 байтами.
class BigNvs final : public hal::INvs {
public:
    Status init() noexcept override { return Status::Ok; }
    Status read(const char* key, void* buffer, Size capacity, Size& len) noexcept override {
        len = 0u;
        if (key == nullptr || !used_ || std::strcmp(key, key_) != 0) return Status::NotFound;
        if (buffer == nullptr || capacity < len_) return Status::InvalidArg;
        auto* out = static_cast<uint8_t*>(buffer);
        for (Size i = 0u; i < len_; ++i) out[i] = data_[i];
        len = len_;
        return Status::Ok;
    }
    Status write(const char* key, const void* data, Size len) noexcept override {
        if (key == nullptr || data == nullptr || len > sizeof(data_)) return Status::InvalidArg;
        Size i = 0u;
        while (key[i] != '\0' && i + 1u < sizeof(key_)) { key_[i] = key[i]; ++i; }
        key_[i] = '\0';
        const auto* in = static_cast<const uint8_t*>(data);
        for (Size k = 0u; k < len; ++k) data_[k] = in[k];
        len_ = len;
        used_ = true;
        return Status::Ok;
    }
    Status erase(const char* key) noexcept override {
        if (key == nullptr || !used_ || std::strcmp(key, key_) != 0) return Status::NotFound;
        used_ = false;
        len_ = 0u;
        return Status::Ok;
    }

private:
    char key_[16]{};
    uint8_t data_[8192]{};
    Size len_ = 0u;
    bool used_ = false;
};

void test_ca_store() {
    std::puts("TLS CA store:");
    net::CaStore store;
    const uint8_t ca1[] = {0x30, 0x03, 1, 2, 3};
    check("CA add", store.add(1u, ca1, sizeof(ca1)) == Status::Ok &&
          store.count() == 1u && store.bundle_len() == sizeof(ca1));
    check("CA duplicate", store.add(1u, ca1, sizeof(ca1)) == Status::AlreadyExists);
    check("CA config", store.config().ca == store.bundle() && store.config().verify);
    hal::mock::MockNvs nvs;
    check("CA save", store.save(nvs) == Status::Ok);
    net::CaStore loaded;
    check("CA load", loaded.load(nvs) == Status::Ok && loaded.bundle_len() == sizeof(ca1));
    check("CA remove", store.remove(1u) == Status::Ok && store.count() == 0u);

    // Несколько DER-сертификатов: load разбирает весь bundle, а не первый 2048-байтный кусок.
    const uint8_t ca2[] = {0x30, 0x04, 4, 5, 6, 7};
    uint8_t big1[1100]{};
    uint8_t big2[1100]{};
    big1[0] = 0x30; big1[1] = 0x82; big1[2] = 0x04; big1[3] = 0x48;
    big2[0] = 0x30; big2[1] = 0x82; big2[2] = 0x04; big2[3] = 0x48;
    for (Size i = 4u; i < sizeof(big1); ++i) {
        big1[i] = 0x11u;
        big2[i] = 0x22u;
    }
    net::CaStore multi;
    check("CA multi add 1", multi.add(1u, big1, sizeof(big1)) == Status::Ok);
    check("CA multi add 2", multi.add(2u, big2, sizeof(big2)) == Status::Ok);
    BigNvs nvs_multi;
    check("CA multi save", multi.save(nvs_multi) == Status::Ok);
    net::CaStore loaded_multi;
    check("CA multi load full bundle",
          loaded_multi.load(nvs_multi) == Status::Ok &&
          loaded_multi.count() == 2u &&
          loaded_multi.bundle_len() == sizeof(big1) + sizeof(big2));
    check("CA multi bundle intact",
          loaded_multi.bundle_len() == sizeof(big1) + sizeof(big2) &&
          std::memcmp(loaded_multi.bundle(), big1, sizeof(big1)) == 0 &&
          std::memcmp(loaded_multi.bundle() + sizeof(big1), big2, sizeof(big2)) == 0);

    // Короткие DER-сертификаты.
    net::CaStore small;
    check("CA small add 1", small.add(5u, ca1, sizeof(ca1)) == Status::Ok);
    check("CA small add 2", small.add(6u, ca2, sizeof(ca2)) == Status::Ok);
    hal::mock::MockNvs nvs_small;
    check("CA small save", small.save(nvs_small) == Status::Ok);
    net::CaStore loaded_small;
    check("CA small load",
          loaded_small.load(nvs_small) == Status::Ok &&
          loaded_small.count() == 2u &&
          loaded_small.bundle_len() == sizeof(ca1) + sizeof(ca2));

    // PEM bundle из нескольких блоков.
    const char pem1[] = "-----BEGIN CERTIFICATE-----\nAAAA\n-----END CERTIFICATE-----\n";
    const char pem2[] = "-----BEGIN CERTIFICATE-----\nBBBB\n-----END CERTIFICATE-----\n";
    net::CaStore pem;
    check("CA pem add 1", pem.add(7u, pem1, sizeof(pem1) - 1u) == Status::Ok);
    check("CA pem add 2", pem.add(8u, pem2, sizeof(pem2) - 1u) == Status::Ok);
    BigNvs nvs_pem;
    check("CA pem save", pem.save(nvs_pem) == Status::Ok);
    net::CaStore loaded_pem;
    check("CA pem multi load",
          loaded_pem.load(nvs_pem) == Status::Ok &&
          loaded_pem.count() == 2u &&
          loaded_pem.bundle_len() == (sizeof(pem1) - 1u) + (sizeof(pem2) - 1u));
}

void test_listener() {
    std::puts("TCP listener:");
    MockFactory factory;
    net::Listener listener;
    check("listener open", listener.open(factory, 2323u) == Status::Ok &&
          listener.listening() && factory.tcp.port() == 2323u);
    net::Socket* accepted = nullptr;
    check("listener accept", listener.accept(accepted) == Status::Ok &&
          accepted == &factory.tcp && listener.same_socket());
    check("listener rearm", listener.rearm() == Status::Ok && listener.listening() &&
          !listener.same_socket());
    listener.close();
    check("listener close", !listener.listening());
}

int g_danger_runs = 0;
void cmd_danger_test(shell::Console&, const char*) { ++g_danger_runs; }

const shell::Command kDangerCommands[] = {
    {"boom", "тестовая опасная команда", &cmd_danger_test, shell::kCommandDangerous},
};

shell::TcpServer::Config shell_config(uint16_t port, const char* token) {
    shell::TcpServer::Config cfg{};
    cfg.port = port;
    cfg.token = token;
    cfg.bind_interface = true;
    cfg.bind_addr[0] = 192u;
    cfg.bind_addr[1] = 168u;
    cfg.bind_addr[2] = 4u;
    cfg.bind_addr[3] = 1u;
    return cfg;
}

bool start_shell_timer() {
    config::OsTimer::Config tc{};
    tc.min_tick_ms = 1u;
    tc.max_tick_ms = 1000u;
    tc.default_tick_ms = 10u;
    tc.alarm_tick_ms = 1000u;
    if (!config::OsTimer::TimeAvailable()) {
        if (config::OsTimer::Init(tc) != Status::Ok) return false;
        if (config::OsTimer::Start() != Status::Ok) return false;
    }
    return config::OsTimer::TimeAvailable();
}

struct TcpOutCtx {
    char buf[2048]{};
    Size len = 0u;
};

void tcp_out_writer(void* ctx, const char* text) noexcept {
    auto* o = static_cast<TcpOutCtx*>(ctx);
    if (o == nullptr || text == nullptr) return;
    while (*text != '\0' && o->len + 1u < sizeof(o->buf)) o->buf[o->len++] = *text++;
    o->buf[o->len] = '\0';
}

void test_tcp_shell() {
    std::puts("Shell over TCP:");
    ScriptSocket sock;
    Endpoint ep{127,0,0,1,4444};
    check("socket connect", sock.connect(ep, 100u) == Status::Ok);
    TcpOutCtx local;
    shell::Console console;
    console.init(&tcp_out_writer, &local);
    shell::TcpConsole port;
    sock.set_send_limit(3u);
    port.attach(sock, console);
    const uint8_t cmd[] = "help\n";
    sock.push(cmd, sizeof(cmd) - 1u);
    check("TCP console poll", port.poll());
    check("TCP shell output with partial sends",
          sock.tx_len() > 0u && contains(sock.tx(), sock.tx_len(), "commands:") &&
          contains(sock.tx(), sock.tx_len(), "version"));
    sock.clear_tx();
    const uint8_t danger[] = "reboot\n";
    sock.push(danger, sizeof(danger) - 1u);
    check("TCP console poll after danger", port.poll());
    check("dangerous denied by default",
          contains(sock.tx(), sock.tx_len(), "denied") &&
          !contains(sock.tx(), sock.tx_len(), "rebooting"));
    port.detach();
    check("local prompt restored after detach",
          local.len > 0u && strstr(local.buf, "> ") != nullptr);
}

void test_tcp_shell_security() {
    std::puts("TCP shell security:");
    MockFactory factory;
    factory.tcp.set_send_limit(3u);
    shell::Console console;
    shell::TcpServer server(factory, console);
    shell::TcpServer::Config cfg = shell_config(2323u, "test-token-123");
    using State = shell::TcpServer::State;

    check("secure shell requires timer", server.begin(cfg) == Status::Unavailable);

    shell::TcpServer::Config bad = cfg;
    bad.port = 0u;
    check("reject port 0", server.begin(bad) == Status::InvalidArg);
    bad = cfg;
    bad.token = nullptr;
    check("reject missing token", server.begin(bad) == Status::InvalidArg);
    bad = cfg;
    bad.token = "short";
    check("reject short token", server.begin(bad) == Status::InvalidArg);
    bad = cfg;
    bad.token = "bad token1";
    check("reject space in token", server.begin(bad) == Status::InvalidArg);
    bad = cfg;
    bad.auth_timeout_ms = 0u;
    check("reject zero timeout", server.begin(bad) == Status::InvalidArg);
    bad = cfg;
    bad.idle_timeout_ms = 0u;
    check("reject zero idle timeout", server.begin(bad) == Status::InvalidArg);
    bad = cfg;
    bad.max_auth_attempts = 0u;
    check("reject zero attempts", server.begin(bad) == Status::InvalidArg);
    bad = cfg;
    bad.max_auth_attempts = 11u;
    check("reject too many attempts", server.begin(bad) == Status::InvalidArg);
    bad = cfg;
    bad.bind_interface = false;
    check("reject listen-all", server.begin(bad) == Status::InvalidArg);
    bad = cfg;
    for (uint8_t& v : bad.bind_addr) v = 0u;
    check("reject zero bind address", server.begin(bad) == Status::InvalidArg);
    bad = cfg;
    bad.allow_peers = true;
    check("reject empty peer mask", server.begin(bad) == Status::InvalidArg);

    check("timer for secure shell", start_shell_timer());

    factory.tcp.set_bind_supported(false);
    check("bind failure is closed", server.begin(cfg) == Status::NotSupported);
    check("not listening after bind failure",
          !server.listening() && server.state() == State::Closed && !server.connected());
    factory.tcp.set_bind_supported(true);

    check("secure begin", server.begin(cfg) == Status::Ok);
    check("listening", server.listening() && server.state() == State::Listening &&
          !server.connected());
    check("bound to configured address",
          factory.tcp.bound() && factory.tcp.port() == 2323u &&
          factory.tcp.bind_addr()[0] == 192u && factory.tcp.bind_addr()[1] == 168u &&
          factory.tcp.bind_addr()[2] == 4u && factory.tcp.bind_addr()[3] == 1u);
    check("second begin rejected", server.begin(cfg) == Status::AlreadyExists);

    server.poll();
    check("client accepted", server.connected() && server.state() == State::Authenticating);
    check("auth prompt sent", contains(factory.tcp.tx(), factory.tcp.tx_len(), "Token:"));

    factory.tcp.clear_tx();
    const uint8_t help[] = "help\n";
    factory.tcp.push(help, sizeof(help) - 1u);
    server.poll();
    check("command before auth rejected",
          contains(factory.tcp.tx(), factory.tcp.tx_len(), "authentication failed") &&
          !contains(factory.tcp.tx(), factory.tcp.tx_len(), "commands:"));
    check("still authenticating", server.connected() && !server.authenticated() &&
          server.state() == State::Authenticating);

    factory.tcp.clear_tx();
    const uint8_t token[] = "test-token-123\n";
    factory.tcp.push(token, sizeof(token) - 1u);
    server.poll();
    check("token accepted", server.authenticated() && server.state() == State::Shell &&
          contains(factory.tcp.tx(), factory.tcp.tx_len(), "OK\r\n> "));

    factory.tcp.clear_tx();
    factory.tcp.push(help, sizeof(help) - 1u);
    server.poll();
    check("help after auth", contains(factory.tcp.tx(), factory.tcp.tx_len(), "commands:"));

    factory.tcp.clear_tx();
    const uint8_t reboot[] = "reboot\n";
    factory.tcp.push(reboot, sizeof(reboot) - 1u);
    server.poll();
    check("dangerous command denied",
          contains(factory.tcp.tx(), factory.tcp.tx_len(), "denied") &&
          !contains(factory.tcp.tx(), factory.tcp.tx_len(), "rebooting"));

    factory.tcp.clear_tx();
    factory.tcp.close();
    server.poll();
    check("disconnect re-arms listener",
          !server.connected() && server.listening() && server.state() == State::Listening);
}

void test_tcp_shell_limits() {
    std::puts("TCP shell limits:");
    using State = shell::TcpServer::State;

    {
        MockFactory f;
        shell::Console console;
        shell::TcpServer server(f, console);
        shell::TcpServer::Config cfg = shell_config(2401u, "lockout-token");
        cfg.max_auth_attempts = 2u;
        cfg.auth_timeout_ms = 1000u;
        check("lockout begin", server.begin(cfg) == Status::Ok);
        server.poll();
        f.tcp.clear_tx();
        const uint8_t bad[] = "wrong1\nwrong2\n";
        f.tcp.push(bad, sizeof(bad) - 1u);
        server.poll();
        check("lockout message", contains(f.tcp.tx(), f.tcp.tx_len(), "too many attempts"));
        check("lockout closes connection",
              !server.connected() && server.listening() && server.state() == State::Listening);
    }

    {
        MockFactory f;
        shell::Console console;
        shell::TcpServer server(f, console);
        shell::TcpServer::Config cfg = shell_config(2402u, "timeout-token");
        cfg.auth_timeout_ms = 100u;
        cfg.max_auth_attempts = 3u;
        check("timeout begin", server.begin(cfg) == Status::Ok);
        server.poll();
        f.tcp.clear_tx();
        const uint64_t t0 = config::OsTimer::NowMs();
        for (unsigned i = 0u; i < 64u && config::OsTimer::NowMs() - t0 < 150u; ++i) {
            config::OsTimer::TickIsr();
        }
        check("timer advanced", config::OsTimer::NowMs() - t0 >= 150u);
        server.poll();
        check("auth timeout message",
              contains(f.tcp.tx(), f.tcp.tx_len(), "authentication timeout"));
        check("auth timeout closes connection",
              !server.connected() && server.listening() && server.state() == State::Listening);
    }

    {
        MockFactory f;
        shell::Console console;
        shell::TcpServer server(f, console);
        shell::TcpServer::Config cfg = shell_config(2403u, "peer-token-123");
        cfg.allow_peers = true;
        cfg.allow_addr[0] = 192u;
        cfg.allow_addr[1] = 168u;
        cfg.allow_addr[2] = 4u;
        cfg.allow_addr[3] = 0u;
        cfg.allow_mask[0] = 255u;
        cfg.allow_mask[1] = 255u;
        cfg.allow_mask[2] = 255u;
        cfg.allow_mask[3] = 0u;
        check("peer filter begin", server.begin(cfg) == Status::Ok);

        f.tcp.set_peer(net::Endpoint{10, 0, 0, 5, 5555u});
        server.poll();
        check("wrong peer denied",
              contains(f.tcp.tx(), f.tcp.tx_len(), "access denied") &&
              !server.connected() && server.state() == State::Listening);

        f.tcp.clear_tx();
        f.tcp.set_peer_supported(false);
        server.poll();
        check("peer lookup failure denied",
              contains(f.tcp.tx(), f.tcp.tx_len(), "access denied") &&
              !server.connected() && server.state() == State::Listening);

        f.tcp.clear_tx();
        f.tcp.set_peer_supported(true);
        f.tcp.set_peer(net::Endpoint{192, 168, 4, 50, 5555u});
        server.poll();
        check("allowed peer reaches auth",
              server.connected() && server.state() == State::Authenticating &&
              contains(f.tcp.tx(), f.tcp.tx_len(), "Token:"));
    }

    {
        MockFactory f;
        shell::Console console;
        shell::TcpServer server(f, console);
        shell::TcpServer::Config cfg = shell_config(2405u, "back-token-123");
        check("overflow recovery begin", server.begin(cfg) == Status::Ok);
        server.poll();
        f.tcp.clear_tx();
        std::string typed;
        typed.append(70u, 'x');
        typed.append(70u, '\b');
        typed += "back-token-123\n";
        f.tcp.push(typed.data(), static_cast<Size>(typed.size()));
        server.poll();
        check("auth overflow cleared by backspace", server.authenticated());
    }

    {
        MockFactory f;
        shell::Console console;
        shell::TcpServer server(f, console);
        shell::TcpServer::Config cfg = shell_config(2406u, "idle-token-123");
        cfg.idle_timeout_ms = 100u;
        check("idle begin", server.begin(cfg) == Status::Ok);
        server.poll();
        const uint8_t token[] = "idle-token-123\n";
        f.tcp.push(token, sizeof(token) - 1u);
        server.poll();
        check("idle: authenticated", server.authenticated());
        f.tcp.clear_tx();
        const uint64_t t0 = config::OsTimer::NowMs();
        for (unsigned i = 0u; i < 64u && config::OsTimer::NowMs() - t0 < 150u; ++i) {
            config::OsTimer::TickIsr();
        }
        check("idle timer advanced", config::OsTimer::NowMs() - t0 >= 150u);
        server.poll();
        check("idle timeout message",
              contains(f.tcp.tx(), f.tcp.tx_len(), "session idle timeout"));
        check("idle timeout closes connection",
              !server.connected() && server.listening() &&
              server.state() == State::Listening);
    }

    {
        g_danger_runs = 0;
        shell::Console console;
        console.init(nullptr, nullptr);
        check("custom command table added", console.add(kDangerCommands, 1u));
        MockFactory f;
        shell::TcpServer server(f, console);
        shell::TcpServer::Config cfg = shell_config(2404u, "danger-token-123");
        cfg.allow_dangerous = true;
        check("dangerous allow begin", server.begin(cfg) == Status::Ok);
        server.poll();
        const uint8_t token[] = "danger-token-123\n";
        f.tcp.push(token, sizeof(token) - 1u);
        server.poll();
        check("dangerous allow auth", server.authenticated());
        const uint8_t refused[] = "boom\n";
        f.tcp.push(refused, sizeof(refused) - 1u);
        server.poll();
        check("dangerous without --yes refused",
              g_danger_runs == 0 &&
              contains(f.tcp.tx(), f.tcp.tx_len(), "requires --yes"));

        f.tcp.clear_tx();
        const uint8_t boom[] = "boom --yes\n";
        f.tcp.push(boom, sizeof(boom) - 1u);
        server.poll();
        check("explicit allow_dangerous runs command", g_danger_runs == 1);
    }
}

void test_http() {
    std::puts("HTTP:");
    MockFactory f;
    const char resp[] =
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Type: text/plain\r\n\r\nhello";
    f.tcp.push(resp, sizeof(resp) - 1u);
    http::Client<512> c;
    http::Response r{};
    char body[32]{};
    Size n = 0u;
    auto sink = [](void* p, const uint8_t* d, Size len) noexcept -> bool {
        auto* st = static_cast<std::pair<char*, Size*>*>(p);
        for (Size i = 0u; i < len && *st->second + 1u < 32u; ++i) st->first[(*st->second)++] = static_cast<char>(d[i]);
        return true;
    };
    std::pair<char*, Size*> st{body, &n};
    check("GET", c.get(f, "http://example.com/hello", r, sink, &st, 100u) == Status::Ok);
    check("status", r.status == 200);
    check("content length", r.content_length == 5u);
    check("content type", std::strcmp(r.content_type, "text/plain") == 0);
    check("body", n == 5u && std::strcmp(body, "hello") == 0);

    // 1xx — промежуточный ответ: его заголовки не должны влиять на финальный.
    {
        MockFactory f100;
        const char interim_resp[] =
            "HTTP/1.1 100 Continue\r\nContent-Length: 99\r\n\r\n"
            "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello";
        f100.tcp.push(interim_resp, sizeof(interim_resp) - 1u);
        char ibody[16]{};
        Size in = 0u;
        std::pair<char*, Size*> ist{ibody, &in};
        http::Response ir{};
        check("1xx interim response skipped",
              c.get(f100, "http://example.com/", ir, sink, &ist, 100u) == Status::Ok);
        check("1xx final status", ir.status == 200);
        check("1xx final body", in == 5u && std::strcmp(ibody, "hello") == 0);
    }
    {
        MockFactory f204;
        const char no_content[] =
            "HTTP/1.1 204 No Content\r\nTransfer-Encoding: chunked\r\n\r\n";
        f204.tcp.push(no_content, sizeof(no_content) - 1u);
        http::Response nr{};
        check("204 bodyless response",
              c.get(f204, "http://example.com/", nr, nullptr, nullptr, 100u) == Status::Ok);
        check("204 status", nr.status == 204);
    }
    {
        MockFactory f304;
        const char not_modified[] =
            "HTTP/1.1 304 Not Modified\r\nContent-Length: 10\r\n\r\n";
        f304.tcp.push(not_modified, sizeof(not_modified) - 1u);
        http::Response tr{};
        check("304 bodyless response",
              c.get(f304, "http://example.com/", tr, nullptr, nullptr, 100u) == Status::Ok);
        check("304 status", tr.status == 304);
    }

    check("HTTPS rejected", c.get(f, "https://example.com/", r) == Status::NotSupported);

    // CR/LF и управляющие символы в host/path не должны попадать в запрос.
    http::Url bad_url{};
    check("CRLF in host rejected",
          !http::parse_url("http://evil.example\r\nX-Injected: 1/", bad_url));
    check("CRLF in path rejected",
          !http::parse_url("http://example.com/a\r\nX-Injected: 1", bad_url));
    check("space in host rejected", !http::parse_url("http://exa mple.com/", bad_url));
    check("space in path rejected", !http::parse_url("http://example.com/a b", bad_url));
    check("CTL in host rejected", !http::parse_url("http://exa\x01mple.com/", bad_url));
    check("CTL in path rejected", !http::parse_url("http://example.com/a\x7f", bad_url));
    check("valid URL with port still parses",
          http::parse_url("http://example.com:8080/path?q=1", bad_url) &&
          bad_url.port == 8080u && std::strcmp(bad_url.host, "example.com") == 0 &&
          std::strcmp(bad_url.path, "/path?q=1") == 0);
    MockFactory finj;
    http::Response r_inj{};
    check("injection request rejected before I/O",
          c.get(finj, "http://evil.example\r\nX-Injected: 1/", r_inj) == Status::InvalidArg &&
          finj.tcp.tx_len() == 0u);

    MockFactory f2;
    const char chunked[] =
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
        "5\r\nhello\r\n0\r\n\r\n";
    f2.tcp.push(chunked, sizeof(chunked) - 1u);
    char body2[16]{};
    Size n2 = 0u;
    std::pair<char*, Size*> st2{body2, &n2};
    http::Response r2{};
    check("chunked GET", c.get(f2, "http://example.com/", r2, sink, &st2, 100u) == Status::Ok);
    check("chunked body", n2 == 5u && std::strcmp(body2, "hello") == 0);

    // Имена заголовков регистронезависимы (RFC 7230), включая chunked.
    MockFactory f3;
    const char lower[] =
        "HTTP/1.1 200 OK\r\ncontent-length: 5\r\nCONTENT-TYPE: text/plain\r\n\r\nhello";
    f3.tcp.push(lower, sizeof(lower) - 1u);
    char body3[16]{};
    Size n3 = 0u;
    std::pair<char*, Size*> st3{body3, &n3};
    http::Response r3{};
    check("case-insensitive headers",
          c.get(f3, "http://example.com/", r3, sink, &st3, 100u) == Status::Ok);
    check("case-insensitive content-length", r3.content_length == 5u);
    check("case-insensitive content-type", std::strcmp(r3.content_type, "text/plain") == 0);
    check("case-insensitive headers body", n3 == 5u && std::strcmp(body3, "hello") == 0);

    MockFactory f4;
    const char lower_chunked[] =
        "HTTP/1.1 200 OK\r\ntransfer-encoding: chunked\r\n\r\n"
        "5\r\nhello\r\n0\r\n\r\n";
    f4.tcp.push(lower_chunked, sizeof(lower_chunked) - 1u);
    char body4[16]{};
    Size n4 = 0u;
    std::pair<char*, Size*> st4{body4, &n4};
    http::Response r4{};
    check("case-insensitive chunked",
          c.get(f4, "http://example.com/", r4, sink, &st4, 100u) == Status::Ok);
    check("case-insensitive chunked body", n4 == 5u && std::strcmp(body4, "hello") == 0);

    // Размер chunk-сегмента проверяет переполнение; мусор после hex отвергается.
    MockFactory f5;
    const char chunk_overflow[] =
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
        "FFFFFFFFFFFFFFFFF\r\n";
    f5.tcp.push(chunk_overflow, sizeof(chunk_overflow) - 1u);
    http::Response r5{};
    check("chunk size overflow rejected",
          c.get(f5, "http://example.com/", r5) == Status::Corruption);

    MockFactory f6;
    const char chunk_junk[] =
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5z\r\nhello\r\n";
    f6.tcp.push(chunk_junk, sizeof(chunk_junk) - 1u);
    http::Response r6{};
    check("chunk size trailing junk rejected",
          c.get(f6, "http://example.com/", r6) == Status::Corruption);

    MockFactory f7;
    const char chunk_ext[] =
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
        "5;ext=1\r\nhello\r\n0\r\n\r\n";
    f7.tcp.push(chunk_ext, sizeof(chunk_ext) - 1u);
    char body7[16]{};
    Size n7 = 0u;
    std::pair<char*, Size*> st7{body7, &n7};
    http::Response r7{};
    check("chunk extension accepted",
          c.get(f7, "http://example.com/", r7, sink, &st7, 100u) == Status::Ok);
    check("chunk extension body", n7 == 5u && std::strcmp(body7, "hello") == 0);

    // Тело до закрытия: EOF — штатное завершение, таймаут ожидания остатка — ошибка.
    MockFactory f8;
    const char close_delimited[] = "HTTP/1.1 200 OK\r\n\r\nhello";
    f8.tcp.push(close_delimited, sizeof(close_delimited) - 1u);
    f8.tcp.mark_eof();
    char body8[16]{};
    Size n8 = 0u;
    std::pair<char*, Size*> st8{body8, &n8};
    http::Response r8{};
    check("close-delimited clean EOF",
          c.get(f8, "http://example.com/", r8, sink, &st8, 100u) == Status::Ok);
    check("close-delimited body", n8 == 5u && std::strcmp(body8, "hello") == 0);

    MockFactory f9;
    const char incomplete[] = "HTTP/1.1 200 OK\r\n\r\nhello";
    f9.tcp.push(incomplete, sizeof(incomplete) - 1u);
    http::Response r9{};
    check("truncated close-delimited body rejected",
          c.get(f9, "http://example.com/", r9) == Status::Timeout);

    MockFactory f10;
    const char short_length[] =
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhel";
    f10.tcp.push(short_length, sizeof(short_length) - 1u);
    f10.tcp.mark_eof();
    http::Response r10{};
    check("early EOF in content-length body rejected",
          c.get(f10, "http://example.com/", r10) != Status::Ok);

    MockFactory f11;
    const char empty_len[] = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
    f11.tcp.push(empty_len, sizeof(empty_len) - 1u);
    http::Response r11{};
    check("zero content-length is complete body",
          c.get(f11, "http://example.com/", r11, nullptr, nullptr, 100u) == Status::Ok);

    // Content-Length: переполнение, мусор и дубли отвергаются.
    MockFactory f12;
    const char cl_overflow[] =
        "HTTP/1.1 200 OK\r\nContent-Length: 18446744073709551616\r\n\r\n";
    f12.tcp.push(cl_overflow, sizeof(cl_overflow) - 1u);
    http::Response r12{};
    check("content-length overflow rejected",
          c.get(f12, "http://example.com/", r12) == Status::Corruption);
    MockFactory f13;
    const char cl_junk[] = "HTTP/1.1 200 OK\r\nContent-Length: 5x\r\n\r\nhello";
    f13.tcp.push(cl_junk, sizeof(cl_junk) - 1u);
    http::Response r13{};
    check("content-length junk rejected",
          c.get(f13, "http://example.com/", r13) == Status::Corruption);
    MockFactory f14;
    const char cl_dup[] =
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Length: 5\r\n\r\nhello";
    f14.tcp.push(cl_dup, sizeof(cl_dup) - 1u);
    http::Response r14{};
    check("duplicate content-length rejected",
          c.get(f14, "http://example.com/", r14) == Status::Corruption);
    MockFactory f15;
    const char cl_dup_diff[] =
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Length: 1\r\n\r\nhello";
    f15.tcp.push(cl_dup_diff, sizeof(cl_dup_diff) - 1u);
    http::Response r15{};
    check("conflicting content-length rejected",
          c.get(f15, "http://example.com/", r15) == Status::Corruption);

    // Слишком много заголовков.
    char many_headers[1024]{};
    Size mh = 0u;
    auto append_hdr = [&](const char* s) noexcept {
        while (*s != '\0' && mh + 1u < sizeof(many_headers)) many_headers[mh++] = *s++;
    };
    append_hdr("HTTP/1.1 200 OK\r\n");
    for (int i = 0; i < 40; ++i) append_hdr("X-A: b\r\n");
    append_hdr("\r\n");
    MockFactory f16;
    f16.tcp.push(many_headers, mh);
    http::Response r16{};
    check("too many headers rejected",
          c.get(f16, "http://example.com/", r16) != Status::Ok);

    // Общий дедлайн запроса: побайтовый медленный ответ не должен длиться вечно.
    config::OsTimer::Config tc{};
    tc.min_tick_ms = 1; tc.max_tick_ms = 1000; tc.default_tick_ms = 1;
    check("HTTP timer init", config::OsTimer::Init(tc) == Status::Ok);
    check("HTTP timer start", config::OsTimer::Start() == Status::Ok);
    {
        MockFactory f17;
        const char slow[] = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
        f17.tcp.push(slow, sizeof(slow) - 1u);
        f17.tcp.recv_advance_ms = 30u;
        http::Response r17{};
        check("overall request deadline enforced",
              c.get(f17, "http://example.com/", r17, nullptr, nullptr, 100u) ==
                  Status::Timeout);
    }
    {
        // 2.3.3: Busy при отправке запроса повторяется до дедлайна без дублей.
        MockFactory f18;
        const char ok[] = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
        f18.tcp.push(ok, sizeof(ok) - 1u);
        BusySendHook busy{};
        busy.sock = &f18.tcp;
        busy.busy_left = 2u;
        f18.tcp.set_send_hook(busy_send_hook, &busy);
        http::Response r18{};
        check("HTTP retries Busy",
              c.get(f18, "http://example.com/busy", r18, nullptr, nullptr, 100u) ==
                  Status::Ok);
        const char expected_req[] =
            "GET /busy HTTP/1.1\r\nHost: example.com\r\nConnection: close\r\n\r\n";
        check("HTTP Busy retry sends request once",
              f18.tcp.tx_len() == sizeof(expected_req) - 1u &&
              std::memcmp(f18.tcp.tx(), expected_req, sizeof(expected_req) - 1u) == 0);
    }
    {
        // Busy после частичной отправки тела: продолжение с того же байта.
        MockFactory f19;
        const char ok[] = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
        f19.tcp.push(ok, sizeof(ok) - 1u);
        const char head[] =
            "POST /busy HTTP/1.1\r\nHost: example.com\r\nConnection: close\r\n"
            "Content-Length: 3\r\nContent-Type: application/octet-stream\r\n\r\n";
        const Size head_len = sizeof(head) - 1u;
        BusySendHook partial{};
        partial.sock = &f19.tcp;
        partial.activate_after = head_len;
        partial.partial_len = 1u;
        partial.busy_left = 2u;
        f19.tcp.set_send_hook(busy_send_hook, &partial);
        http::Response r19{};
        check("HTTP POST survives Busy after partial body",
              c.post(f19, "http://example.com/busy", "abc", 3u, r19, nullptr, nullptr,
                     100u) == Status::Ok);
        const char expected[] =
            "POST /busy HTTP/1.1\r\nHost: example.com\r\nConnection: close\r\n"
            "Content-Length: 3\r\nContent-Type: application/octet-stream\r\n\r\nabc";
        check("HTTP partial body + Busy keeps request intact",
              f19.tcp.tx_len() == sizeof(expected) - 1u &&
              std::memcmp(f19.tcp.tx(), expected, sizeof(expected) - 1u) == 0);
    }
    {
        // Исчерпание дедлайна на Busy: запрос закрывает соединение и возвращает Timeout.
        MockFactory f20;
        const char ok[] = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
        f20.tcp.push(ok, sizeof(ok) - 1u);
        BusySendHook stuck{};
        stuck.sock = &f20.tcp;
        stuck.forever = true;
        stuck.advance_ms = 1u;
        f20.tcp.set_send_hook(busy_send_hook, &stuck);
        http::Response r20{};
        check("HTTP Busy until deadline times out",
              c.get(f20, "http://example.com/busy", r20, nullptr, nullptr, 5u) ==
                  Status::Timeout);
        check("HTTP Busy exhaustion closes connection", !f20.tcp.open());
    }
    check("HTTP timer stop", config::OsTimer::Stop() == Status::Ok);
}

Size build_dns_reply(uint8_t* out, Size cap, const uint8_t* query, Size qn,
                     uint16_t xid, bool corrupt_question,
                     const uint8_t ip[4]) noexcept {
    if (qn < 18u || 12u + (qn - 12u) + 16u > cap) return 0u;
    out[0] = static_cast<uint8_t>(xid >> 8u);
    out[1] = static_cast<uint8_t>(xid);
    out[2] = 0x81u; out[3] = 0x80u;
    out[4] = 0x00u; out[5] = 0x01u;
    out[6] = 0x00u; out[7] = 0x01u;
    out[8] = 0x00u; out[9] = 0x00u;
    out[10] = 0x00u; out[11] = 0x00u;
    const Size qlen = qn - 12u;
    for (Size i = 0u; i < qlen; ++i) out[12u + i] = query[12u + i];
    if (corrupt_question && qlen > 1u) out[12u + 1u] ^= 0x01u;
    Size pos = static_cast<Size>(12u + qlen);
    out[pos++] = 0xC0u; out[pos++] = 0x0Cu;
    out[pos++] = 0x00u; out[pos++] = 0x01u;
    out[pos++] = 0x00u; out[pos++] = 0x01u;
    out[pos++] = 0x00u; out[pos++] = 0x00u;
    out[pos++] = 0x00u; out[pos++] = 0x3Cu;
    out[pos++] = 0x00u; out[pos++] = 0x04u;
    for (uint8_t i = 0u; i < 4u; ++i) out[pos++] = ip[i];
    return pos;
}

// Ответ с цепочкой CNAME (owner ссылается на rdata предыдущей записи) и A на конец цепочки.
Size build_dns_cname_reply(uint8_t* out, Size cap, const uint8_t* query, Size qn,
                           uint16_t xid, uint8_t chain_len,
                           const uint8_t ip[4]) noexcept {
    if (out == nullptr || query == nullptr || qn < 18u) return 0u;
    const Size qlen = qn - 12u;
    if (12u + qlen + 16u > cap) return 0u;
    out[0] = static_cast<uint8_t>(xid >> 8u);
    out[1] = static_cast<uint8_t>(xid);
    out[2] = 0x81u; out[3] = 0x80u;
    out[4] = 0x00u; out[5] = 0x01u;
    out[6] = 0x00u; out[7] = static_cast<uint8_t>(chain_len + 1u);
    out[8] = 0x00u; out[9] = 0x00u; out[10] = 0x00u; out[11] = 0x00u;
    for (Size i = 0u; i < qlen; ++i) out[12u + i] = query[12u + i];
    Size pos = 12u + qlen;
    Size owner_ptr = 12u;
    for (uint8_t i = 0u; i < chain_len; ++i) {
        char name[32]{};
        const int written = std::snprintf(name, sizeof(name), "c%u.example.com",
                                          static_cast<unsigned>(i));
        if (written <= 0 || static_cast<Size>(written) >= sizeof(name)) return 0u;
        if (owner_ptr >= 0x4000u || pos + 2u + 10u + static_cast<Size>(written) + 2u > cap) {
            return 0u;
        }
        out[pos++] = static_cast<uint8_t>(0xC0u | (owner_ptr >> 8u));
        out[pos++] = static_cast<uint8_t>(owner_ptr & 0xFFu);
        out[pos++] = 0x00u; out[pos++] = 0x05u;   // type CNAME
        out[pos++] = 0x00u; out[pos++] = 0x01u;   // class IN
        out[pos++] = 0x00u; out[pos++] = 0x00u; out[pos++] = 0x00u; out[pos++] = 0x00u;
        const Size rdlen_off = pos;
        out[pos++] = 0x00u; out[pos++] = 0x00u;
        const Size data_off = pos;
        const char* p = name;
        while (*p != '\0') {
            const char* dot = p;
            while (*dot != '\0' && *dot != '.') ++dot;
            const Size label = static_cast<Size>(dot - p);
            if (label == 0u || label > 63u || pos + 1u + label > cap) return 0u;
            out[pos++] = static_cast<uint8_t>(label);
            for (Size k = 0u; k < label; ++k) out[pos++] = static_cast<uint8_t>(p[k]);
            p = (*dot == '.') ? dot + 1 : dot;
        }
        if (pos + 1u > cap) return 0u;
        out[pos++] = 0x00u;
        const Size rdlen = pos - data_off;
        out[rdlen_off] = static_cast<uint8_t>(rdlen >> 8u);
        out[rdlen_off + 1u] = static_cast<uint8_t>(rdlen & 0xFFu);
        owner_ptr = data_off;
    }
    if (owner_ptr >= 0x4000u || pos + 2u + 10u + 4u > cap) return 0u;
    out[pos++] = static_cast<uint8_t>(0xC0u | (owner_ptr >> 8u));
    out[pos++] = static_cast<uint8_t>(owner_ptr & 0xFFu);
    out[pos++] = 0x00u; out[pos++] = 0x01u;   // type A
    out[pos++] = 0x00u; out[pos++] = 0x01u;   // class IN
    out[pos++] = 0x00u; out[pos++] = 0x00u; out[pos++] = 0x00u; out[pos++] = 0x00u;
    out[pos++] = 0x00u; out[pos++] = 0x04u;
    for (uint8_t k = 0u; k < 4u; ++k) out[pos++] = ip[k];
    return pos;
}

void test_dns() {
    std::puts("DNS:");
    MockFactory f;
    DnsClient client;
    const uint8_t dns[4] = {127, 0, 0, 1};
    const net::Endpoint server{127, 0, 0, 1, 53};

    f.udp.reset();
    f.udp.set_from(server);
    uint16_t xid1 = 0u;
    f.udp.set_on_send([&](const uint8_t* q, Size n, UdpScriptSocket& s) {
        xid1 = static_cast<uint16_t>((q[0] << 8) | q[1]);
        uint8_t reply[512]{};
        const uint8_t ip[4] = {10, 1, 2, 3};
        const Size rn = build_dns_reply(reply, sizeof(reply), q, n, xid1, false, ip);
        s.push(reply, rn);
    });
    net::Endpoint out{};
    Status st = client.resolve(f.udp, dns, "example.com", out, 100u);
    check("DNS good response accepted", st == Status::Ok &&
          out.addr[0] == 10 && out.addr[1] == 1 && out.addr[2] == 2 && out.addr[3] == 3);
    check("DNS query XID not fixed", xid1 != 0x1234u);

    f.udp.reset();
    f.udp.set_from(server);
    uint16_t xid2 = 0u;
    f.udp.set_on_send([&](const uint8_t* q, Size n, UdpScriptSocket& s) {
        xid2 = static_cast<uint16_t>((q[0] << 8) | q[1]);
        uint8_t reply[512]{};
        const uint8_t ip[4] = {10, 1, 2, 4};
        const Size rn = build_dns_reply(reply, sizeof(reply), q, n, xid2, false, ip);
        s.push(reply, rn);
    });
    check("DNS second query accepted", client.resolve(f.udp, dns, "example.com", out, 100u) == Status::Ok);
    check("DNS query XID varies", xid1 != xid2);

    f.udp.reset();
    f.udp.set_from(server);
    uint16_t xid3 = 0u;
    f.udp.set_on_send([&](const uint8_t* q, Size n, UdpScriptSocket& s) {
        xid3 = static_cast<uint16_t>((q[0] << 8) | q[1]);
        uint8_t bad[512]{};
        uint8_t good[512]{};
        const uint8_t bad_ip[4] = {6, 6, 6, 6};
        const uint8_t good_ip[4] = {5, 6, 7, 8};
        const Size bn = build_dns_reply(bad, sizeof(bad), q, n,
                                        static_cast<uint16_t>(xid3 ^ 0x0100u), false, bad_ip);
        const Size gn = build_dns_reply(good, sizeof(good), q, n, xid3, false, good_ip);
        s.push(bad, bn);
        s.push(good, gn);
    });
    st = client.resolve(f.udp, dns, "example.com", out, 100u);
    check("DNS wrong XID rejected, good accepted", st == Status::Ok &&
          out.addr[0] == 5 && out.addr[3] == 8);

    f.udp.reset();
    f.udp.set_from(server);
    f.udp.set_on_send([&](const uint8_t* q, Size n, UdpScriptSocket& s) {
        const uint16_t xid = static_cast<uint16_t>((q[0] << 8) | q[1]);
        uint8_t bad[512]{};
        uint8_t good[512]{};
        const uint8_t bad_ip[4] = {4, 3, 2, 1};
        const uint8_t good_ip[4] = {5, 6, 7, 9};
        const Size bn = build_dns_reply(bad, sizeof(bad), q, n, xid, true, bad_ip);
        const Size gn = build_dns_reply(good, sizeof(good), q, n, xid, false, good_ip);
        s.push(bad, bn);
        s.push(good, gn);
    });
    st = client.resolve(f.udp, dns, "example.com", out, 100u);
    check("DNS wrong question rejected, good accepted", st == Status::Ok &&
          out.addr[0] == 5 && out.addr[3] == 9);

    f.udp.reset();
    f.udp.set_from(server);
    f.udp.set_on_send([&](const uint8_t* q, Size n, UdpScriptSocket& s) {
        const uint16_t xid = static_cast<uint16_t>((q[0] << 8) | q[1]);
        uint8_t r1[512]{};
        uint8_t r2[512]{};
        uint8_t r3[512]{};
        const uint8_t ip1[4] = {9, 9, 9, 9};
        const uint8_t ip2[4] = {8, 8, 8, 8};
        const uint8_t ip3[4] = {5, 6, 7, 10};
        const Size n1 = build_dns_reply(r1, sizeof(r1), q, n, xid, false, ip1);
        const Size n2 = build_dns_reply(r2, sizeof(r2), q, n, xid, false, ip2);
        const Size n3 = build_dns_reply(r3, sizeof(r3), q, n, xid, false, ip3);
        s.push_from(r1, n1, net::Endpoint{127, 0, 0, 2, 53});
        s.push_from(r2, n2, net::Endpoint{127, 0, 0, 1, 54});
        s.push_from(r3, n3, net::Endpoint{127, 0, 0, 1, 53});
    });
    st = client.resolve(f.udp, dns, "example.com", out, 100u);
    check("DNS wrong source rejected, good accepted", st == Status::Ok &&
          out.addr[0] == 5 && out.addr[3] == 10);

    // A-запись с чужим owner name не принимается; правильная после неё — принимается.
    f.udp.reset();
    f.udp.set_from(server);
    f.udp.set_on_send([&](const uint8_t* q, Size n, UdpScriptSocket& s) {
        const uint16_t xid = static_cast<uint16_t>((q[0] << 8) | q[1]);
        uint8_t bad[512]{};
        uint8_t good[512]{};
        const uint8_t bad_ip[4] = {6, 6, 6, 6};
        const uint8_t good_ip[4] = {5, 6, 7, 11};
        Size bn = build_dns_reply(bad, sizeof(bad), q, n, xid, false, bad_ip);
        if (bn != 0u) {
            static const uint8_t other[] = {5, 'o', 't', 'h', 'e', 'r', 0};
            const Size ans = 12u + (n - 12u);
            if (ans + 2u <= bn && bn + sizeof(other) - 2u <= sizeof(bad)) {
                std::memmove(bad + ans + sizeof(other), bad + ans + 2u, bn - (ans + 2u));
                std::memcpy(bad + ans, other, sizeof(other));
                bn += sizeof(other) - 2u;
            }
        }
        const Size gn = build_dns_reply(good, sizeof(good), q, n, xid, false, good_ip);
        s.push(bad, bn);
        s.push(good, gn);
    });
    st = client.resolve(f.udp, dns, "example.com", out, 100u);
    check("DNS wrong owner rejected, good accepted", st == Status::Ok &&
          out.addr[0] == 5 && out.addr[3] == 11);

    // CNAME: A-запись с owner-name из цепочки CNAME принимается.
    f.udp.reset();
    f.udp.set_from(server);
    f.udp.set_on_send([&](const uint8_t* q, Size n, UdpScriptSocket& s) {
        const uint16_t xid = static_cast<uint16_t>((q[0] << 8) | q[1]);
        uint8_t reply[512]{};
        const uint8_t ip[4] = {10, 9, 8, 7};
        const Size rn = build_dns_cname_reply(reply, sizeof(reply), q, n, xid, 1u, ip);
        s.push(reply, rn);
    });
    st = client.resolve(f.udp, dns, "alias.example.com", out, 100u);
    check("DNS CNAME target owner accepted", st == Status::Ok &&
          out.addr[0] == 10 && out.addr[3] == 7);

    // Цепочка из двух CNAME до A.
    f.udp.reset();
    f.udp.set_from(server);
    f.udp.set_on_send([&](const uint8_t* q, Size n, UdpScriptSocket& s) {
        const uint16_t xid = static_cast<uint16_t>((q[0] << 8) | q[1]);
        uint8_t reply[512]{};
        const uint8_t ip[4] = {10, 9, 8, 6};
        const Size rn = build_dns_cname_reply(reply, sizeof(reply), q, n, xid, 2u, ip);
        s.push(reply, rn);
    });
    st = client.resolve(f.udp, dns, "alias.example.com", out, 100u);
    check("DNS CNAME chain accepted", st == Status::Ok &&
          out.addr[0] == 10 && out.addr[3] == 6);

    // Слишком длинная цепочка CNAME отвергается (лимит), а не принимается за бесконечный цикл.
    f.udp.reset();
    f.udp.set_from(server);
    f.udp.set_on_send([&](const uint8_t* q, Size n, UdpScriptSocket& s) {
        const uint16_t xid = static_cast<uint16_t>((q[0] << 8) | q[1]);
        uint8_t reply[512]{};
        const uint8_t ip[4] = {10, 9, 8, 5};
        const Size rn = build_dns_cname_reply(reply, sizeof(reply), q, n, xid, 9u, ip);
        s.push(reply, rn);
    });
    st = client.resolve(f.udp, dns, "alias.example.com", out, 100u);
    check("DNS overlong CNAME chain rejected", st == Status::Timeout);

    // Таймаут resolve соблюдается: сокету передаётся оставшееся время, а не 500 мс.
    config::OsTimer::Config tc{};
    tc.min_tick_ms = 1;
    tc.max_tick_ms = 1000;
    tc.default_tick_ms = 1;
    check("DNS timer init", config::OsTimer::Init(tc) == Status::Ok);
    check("DNS timer start", config::OsTimer::Start() == Status::Ok);
    f.udp.reset();
    f.udp.set_from(server);
    f.udp.recv_advance = true;
    const uint64_t t0 = config::OsTimer::NowMs();
    st = client.resolve(f.udp, dns, "example.com", out, 100u);
    check("DNS honors overall timeout", st == Status::Timeout &&
          f.udp.recv_timeout == 100u && config::OsTimer::NowMs() - t0 <= 150u);
    check("DNS timer stop", config::OsTimer::Stop() == Status::Ok);
}

uint32_t get_le32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

void put_le32(uint8_t* p, uint32_t v) noexcept {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16);
    p[3] = static_cast<uint8_t>(v >> 24);
}

uint8_t dhcp_option_type(const uint8_t* pkt, Size len) noexcept {
    if (pkt == nullptr || len < 240u) return 0u;
    Size pos = 240u;
    while (pos < len) {
        const uint8_t code = pkt[pos++];
        if (code == 0u) continue;
        if (code == 255u) break;
        if (pos >= len) return 0u;
        const uint8_t olen = pkt[pos++];
        if (pos + olen > len) return 0u;
        if (code == 53u && olen >= 1u) return pkt[pos];
        pos = static_cast<Size>(pos + olen);
    }
    return 0u;
}

bool dhcp_option4(const uint8_t* pkt, Size len, uint8_t want, uint8_t out[4]) noexcept {
    if (pkt == nullptr || len < 240u || out == nullptr) return false;
    Size pos = 240u;
    while (pos < len) {
        const uint8_t code = pkt[pos++];
        if (code == 0u) continue;
        if (code == 255u) break;
        if (pos >= len) return false;
        const uint8_t olen = pkt[pos++];
        if (pos + olen > len) return false;
        if (code == want && olen >= 4u) {
            for (uint8_t i = 0u; i < 4u; ++i) out[i] = pkt[pos + i];
            return true;
        }
        pos = static_cast<Size>(pos + olen);
    }
    return false;
}

Size build_dhcp_reply(uint8_t* out, Size cap, const uint8_t* req, Size req_len,
                      uint8_t type, const uint8_t ip[4], const uint8_t srv[4],
                      const uint8_t mac[6], bool include_server,
                      uint32_t xid_xor) noexcept {
    if (out == nullptr || req == nullptr || req_len < 240u || cap < 340u) return 0u;
    for (Size i = 0u; i < 240u; ++i) out[i] = 0u;
    out[0] = 2u; out[1] = 1u; out[2] = 6u;
    put_le32(out + 4u, get_le32(req + 4u) ^ xid_xor);
    for (uint8_t i = 0u; i < 4u; ++i) out[16u + i] = ip[i];
    for (uint8_t i = 0u; i < 6u; ++i) out[28u + i] = mac[i];
    out[236] = 0x63u; out[237] = 0x82u; out[238] = 0x53u; out[239] = 0x63u;
    Size pos = 240u;
    out[pos++] = 53u; out[pos++] = 1u; out[pos++] = type;
    if (include_server) {
        out[pos++] = 54u; out[pos++] = 4u;
        for (uint8_t i = 0u; i < 4u; ++i) out[pos++] = srv[i];
    }
    out[pos++] = 1u; out[pos++] = 4u;
    out[pos++] = 255u; out[pos++] = 255u; out[pos++] = 255u; out[pos++] = 0u;
    out[pos++] = 3u; out[pos++] = 4u;
    out[pos++] = 10u; out[pos++] = 0u; out[pos++] = 0u; out[pos++] = 1u;
    out[pos++] = 6u; out[pos++] = 4u;
    out[pos++] = 8u; out[pos++] = 8u; out[pos++] = 8u; out[pos++] = 8u;
    out[pos++] = 51u; out[pos++] = 4u;
    out[pos++] = 0u; out[pos++] = 0u; out[pos++] = 0x0Eu; out[pos++] = 0x10u;
    out[pos++] = 255u;
    return pos;
}

void test_dhcp() {
    std::puts("DHCP:");
    MockFactory f;
    DhcpClient client;
    const uint8_t mac[6] = {2, 0x4D, 0x43, 0, 0, 1};
    const uint8_t wrong_mac[6] = {2, 0x4D, 0x43, 0, 0, 2};
    const uint8_t ip[4] = {10, 0, 0, 7};
    const uint8_t wrong_ip[4] = {10, 0, 0, 8};
    const uint8_t zero_ip[4] = {0, 0, 0, 0};
    const uint8_t server[4] = {10, 0, 0, 1};
    const uint8_t wrong_server[4] = {10, 0, 0, 2};
    const net::Endpoint from{10, 0, 0, 1, 67};
    auto fresh = [&]() {
        f.udp.reset();
        f.udp.set_from(from);
    };

    fresh();
    uint32_t offer_xid = 0u;
    int sends = 0;
    bool same_xid = false;
    bool req50 = false;
    bool req54 = false;
    f.udp.set_on_send([&](const uint8_t* req, Size n, UdpScriptSocket& s) {
        ++sends;
        const uint8_t msg = dhcp_option_type(req, n);
        uint8_t resp[340]{};
        if (msg == 1u) {
            offer_xid = get_le32(req + 4u);
            const Size rn = build_dhcp_reply(resp, sizeof(resp), req, n, 2u,
                                             ip, server, mac, true, 0u);
            s.push(resp, rn);
        } else if (msg == 3u) {
            same_xid = get_le32(req + 4u) == offer_xid;
            uint8_t oip[4]{};
            uint8_t osrv[4]{};
            req50 = dhcp_option4(req, n, 50u, oip) && oip[0] == 10u && oip[3] == 7u;
            req54 = dhcp_option4(req, n, 54u, osrv) && osrv[0] == 10u && osrv[3] == 1u;
            const Size rn = build_dhcp_reply(resp, sizeof(resp), req, n, 5u,
                                             ip, server, mac, true, 0u);
            s.push(resp, rn);
        }
    });
    DhcpLease lease{};
    check("DHCP OFFER->REQUEST->ACK accepted",
          client.acquire(f.udp, mac, lease, 100u) == Status::Ok);
    check("DHCP lease fields", lease.ip[3] == 7u && lease.server[3] == 1u &&
          lease.gw[3] == 1u && lease.dns[0] == 8u && lease.lease_s == 3600u);
    check("DHCP request carries offered IP/server ID",
          sends == 2 && same_xid && req50 && req54);
    check("DHCP xid nonzero", offer_xid != 0u);

    fresh();
    sends = 0;
    uint32_t offer_xid2 = 0u;
    f.udp.set_on_send([&](const uint8_t* req, Size n, UdpScriptSocket& s) {
        ++sends;
        offer_xid2 = get_le32(req + 4u);
        uint8_t resp[340]{};
        const Size rn = build_dhcp_reply(resp, sizeof(resp), req, n, 2u,
                                         ip, server, mac, true, 0u);
        s.push(resp, rn);
    });
    lease = DhcpLease{};
    check("DHCP OFFER alone not accepted",
          client.acquire(f.udp, mac, lease, 100u) != Status::Ok);
    check("DHCP REQUEST sent after OFFER", sends == 2);
    check("DHCP xid varies between acquires",
          offer_xid2 != 0u && offer_xid2 != offer_xid);

    fresh();
    f.udp.set_on_send([&](const uint8_t* req, Size n, UdpScriptSocket& s) {
        const uint8_t msg = dhcp_option_type(req, n);
        uint8_t resp[340]{};
        if (msg == 1u) {
            Size rn = build_dhcp_reply(resp, sizeof(resp), req, n, 2u,
                                       ip, server, mac, true, 1u);
            s.push(resp, rn);
            rn = build_dhcp_reply(resp, sizeof(resp), req, n, 2u,
                                  ip, server, wrong_mac, true, 0u);
            s.push(resp, rn);
            rn = build_dhcp_reply(resp, sizeof(resp), req, n, 2u,
                                  ip, server, mac, false, 0u);
            s.push(resp, rn);
            rn = build_dhcp_reply(resp, sizeof(resp), req, n, 2u,
                                  zero_ip, server, mac, true, 0u);
            s.push(resp, rn);
            rn = build_dhcp_reply(resp, sizeof(resp), req, n, 2u,
                                  ip, server, mac, true, 0u);
            s.push(resp, rn);
        } else if (msg == 3u) {
            const Size rn = build_dhcp_reply(resp, sizeof(resp), req, n, 5u,
                                             ip, server, mac, true, 0u);
            s.push(resp, rn);
        }
    });
    lease = DhcpLease{};
    check("DHCP bad OFFERs ignored",
          client.acquire(f.udp, mac, lease, 100u) == Status::Ok &&
          lease.ip[3] == 7u && lease.server[3] == 1u);

    fresh();
    f.udp.set_on_send([&](const uint8_t* req, Size n, UdpScriptSocket& s) {
        const uint8_t msg = dhcp_option_type(req, n);
        uint8_t resp[340]{};
        if (msg == 1u) {
            const Size rn = build_dhcp_reply(resp, sizeof(resp), req, n, 2u,
                                             ip, server, mac, true, 0u);
            s.push(resp, rn);
        } else if (msg == 3u) {
            Size rn = build_dhcp_reply(resp, sizeof(resp), req, n, 5u,
                                       ip, server, mac, true, 1u);
            s.push(resp, rn);
            rn = build_dhcp_reply(resp, sizeof(resp), req, n, 5u,
                                  ip, server, wrong_mac, true, 0u);
            s.push(resp, rn);
            rn = build_dhcp_reply(resp, sizeof(resp), req, n, 5u,
                                  wrong_ip, server, mac, true, 0u);
            s.push(resp, rn);
            rn = build_dhcp_reply(resp, sizeof(resp), req, n, 5u,
                                  ip, wrong_server, mac, true, 0u);
            s.push(resp, rn);
            rn = build_dhcp_reply(resp, sizeof(resp), req, n, 5u,
                                  ip, server, mac, false, 0u);
            s.push(resp, rn);
            rn = build_dhcp_reply(resp, sizeof(resp), req, n, 5u,
                                  ip, server, mac, true, 0u);
            s.push(resp, rn);
        }
    });
    lease = DhcpLease{};
    check("DHCP bad ACKs ignored",
          client.acquire(f.udp, mac, lease, 100u) == Status::Ok &&
          lease.ip[3] == 7u && lease.server[3] == 1u);

    fresh();
    f.udp.set_on_send([&](const uint8_t* req, Size n, UdpScriptSocket& s) {
        const uint8_t msg = dhcp_option_type(req, n);
        uint8_t resp[340]{};
        if (msg == 1u) {
            const Size rn = build_dhcp_reply(resp, sizeof(resp), req, n, 2u,
                                             ip, server, mac, true, 0u);
            s.push(resp, rn);
        } else if (msg == 3u) {
            const Size rn = build_dhcp_reply(resp, sizeof(resp), req, n, 7u,
                                             zero_ip, server, mac, true, 0u);
            s.push(resp, rn);
        }
    });
    lease = DhcpLease{};
    check("DHCP NAK rejected",
          client.acquire(f.udp, mac, lease, 100u) == Status::Aborted);

    config::OsTimer::Config tc{};
    tc.min_tick_ms = 1;
    tc.max_tick_ms = 1000;
    tc.default_tick_ms = 1;
    check("DHCP timer init", config::OsTimer::Init(tc) == Status::Ok);
    check("DHCP timer start", config::OsTimer::Start() == Status::Ok);

    fresh();
    f.udp.recv_advance = true;
    int discover_sends = 0;
    int request_sends = 0;
    f.udp.set_on_send([&](const uint8_t* req, Size n, UdpScriptSocket& s) {
        const uint8_t msg = dhcp_option_type(req, n);
        uint8_t resp[340]{};
        if (msg == 1u) {
            ++discover_sends;
            if (discover_sends >= 2) {
                const Size rn = build_dhcp_reply(resp, sizeof(resp), req, n, 2u,
                                                 ip, server, mac, true, 0u);
                s.push(resp, rn);
            }
        } else if (msg == 3u) {
            ++request_sends;
            if (request_sends >= 2) {
                const Size rn = build_dhcp_reply(resp, sizeof(resp), req, n, 5u,
                                                 ip, server, mac, true, 0u);
                s.push(resp, rn);
            }
        }
    });
    lease = DhcpLease{};
    check("DHCP retransmits DISCOVER and REQUEST",
          client.acquire(f.udp, mac, lease, 1200u) == Status::Ok &&
          discover_sends == 2 && request_sends == 2 && lease.ip[3] == 7u);

    fresh();
    f.udp.recv_advance = true;
    int renew_sends = 0;
    f.udp.set_on_send([&](const uint8_t* req, Size n, UdpScriptSocket& s) {
        ++renew_sends;
        uint8_t resp[340]{};
        if (renew_sends >= 2) {
            const Size rn = build_dhcp_reply(resp, sizeof(resp), req, n, 5u,
                                             ip, server, mac, true, 0u);
            s.push(resp, rn);
        }
    });
    DhcpLease old = lease;
    check("DHCP retransmits renew",
          client.renew(f.udp, mac, old, 1200u) == Status::Ok &&
          renew_sends == 2);
    check("DHCP timer stop", config::OsTimer::Stop() == Status::Ok);
}

void put_u32(uint8_t* p, uint32_t v) noexcept {
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>(v >> 16);
    p[2] = static_cast<uint8_t>(v >> 8);
    p[3] = static_cast<uint8_t>(v);
}

void build_sntp_reply(uint8_t* resp, const uint8_t* req, uint8_t flags,
                      uint8_t stratum, uint8_t poll, uint8_t precision,
                      uint32_t root_delay, uint32_t root_dispersion,
                      uint32_t epoch, bool echo_origin) noexcept {
    for (uint8_t i = 0u; i < 48u; ++i) resp[i] = 0u;
    resp[0] = flags;
    resp[1] = stratum;
    resp[2] = poll;
    resp[3] = precision;
    put_u32(resp + 4u, root_delay);
    put_u32(resp + 8u, root_dispersion);
    if (echo_origin) {
        for (uint8_t i = 0u; i < 8u; ++i) resp[24u + i] = req[40u + i];
    }
    const uint64_t ntp = 2208988800ull + epoch;
    put_u32(resp + 40u, static_cast<uint32_t>(ntp));
}

void test_sntp() {
    std::puts("SNTP:");
    config::OsTimer::Config tc{};
    tc.min_tick_ms = 1; tc.max_tick_ms = 1000; tc.default_tick_ms = 1;
    check("timer init", config::OsTimer::Init(tc) == Status::Ok);
    rtc::SoftBackend rtc_backend;
    rtc::WallClock::instance().attach(&rtc_backend);

    MockFactory f;
    const net::Endpoint server{127, 0, 0, 1, 123};
    constexpr uint8_t kGoodFlags = (0u << 6) | (4u << 3) | 4u;
    constexpr uint8_t kPrecision = static_cast<uint8_t>(-20);
    constexpr uint32_t kEpoch = 1767225600u;

    f.udp.reset();
    f.udp.set_from(server);
    f.udp.set_on_send([&](const uint8_t* req, Size, UdpScriptSocket& s) {
        uint8_t resp[48]{};
        build_sntp_reply(resp, req, kGoodFlags, 1u, 6u, kPrecision, 0u, 0u, kEpoch, true);
        s.push(resp, sizeof(resp));
    });
    sntp::Result out{};
    check("query", sntp::query(f, "pool.ntp.org", 100u, out) == Status::Ok);
    check("epoch", out.epoch_seconds == kEpoch && out.stratum == 1u);

    auto run_bad = [&](const char* what, uint8_t flags, uint8_t stratum,
                       uint8_t poll, uint8_t precision, uint32_t root_delay,
                       uint32_t root_dispersion, bool echo_origin) {
        f.udp.reset();
        f.udp.set_from(server);
        f.udp.set_on_send([&](const uint8_t* req, Size, UdpScriptSocket& s) {
            uint8_t resp[48]{};
            build_sntp_reply(resp, req, flags, stratum, poll, precision,
                             root_delay, root_dispersion, kEpoch, echo_origin);
            s.push(resp, sizeof(resp));
        });
        sntp::Result bad{};
        check(what, sntp::query(f, "pool.ntp.org", 100u, bad) != Status::Ok);
    };
    run_bad("bad origin rejected", kGoodFlags, 1u, 6u, kPrecision, 0u, 0u, false);
    run_bad("bad stratum rejected", kGoodFlags, 16u, 6u, kPrecision, 0u, 0u, true);
    run_bad("bad poll rejected", kGoodFlags, 1u, 3u, kPrecision, 0u, 0u, true);
    run_bad("bad precision rejected", kGoodFlags, 1u, 6u, 5u, 0u, 0u, true);
    run_bad("bad leap rejected", 0xE4u, 1u, 6u, kPrecision, 0u, 0u, true);
    run_bad("bad root delay rejected", kGoodFlags, 1u, 6u, kPrecision,
            6u * 65536u, 0u, true);
    run_bad("bad root dispersion rejected", kGoodFlags, 1u, 6u, kPrecision,
            0u, 6u * 65536u, true);
    run_bad("bad version rejected", 0x14u, 1u, 6u, kPrecision, 0u, 0u, true);

    f.udp.reset();
    f.udp.set_from(net::Endpoint{127, 0, 0, 1, 124});
    f.udp.set_on_send([&](const uint8_t* req, Size, UdpScriptSocket& s) {
        uint8_t resp[48]{};
        build_sntp_reply(resp, req, kGoodFlags, 1u, 6u, kPrecision, 0u, 0u, kEpoch, true);
        s.push(resp, sizeof(resp));
    });
    sntp::Result bad_source{};
    check("wrong source rejected",
          sntp::query(f, "pool.ntp.org", 100u, bad_source) != Status::Ok);

    f.udp.reset();
    f.udp.set_from(server);
    f.udp.set_on_send([&](const uint8_t* req, Size, UdpScriptSocket& s) {
        uint8_t resp[48]{};
        build_sntp_reply(resp, req, kGoodFlags, 1u, 6u, kPrecision, 0u, 0u, kEpoch, true);
        s.push(resp, sizeof(resp));
    });
    check("sync", sntp::sync(f, "pool.ntp.org", 100u, out) == Status::Ok);
    check("OS time set", config::OsTimer::NowEpochSeconds() == kEpoch);
    check("RTC persisted", rtc_backend.valid());

    f.udp.reset();
    f.udp.set_from(server);
    f.udp.set_on_send([&](const uint8_t* req, Size, UdpScriptSocket& s) {
        uint8_t resp[48]{};
        build_sntp_reply(resp, req, kGoodFlags, 1u, 6u, kPrecision, 0u, 0u,
                         kEpoch + 2u, true);
        s.push(resp, sizeof(resp));
    });
    sntp::TimeWindow narrow{};
    narrow.min_epoch_s = kEpoch;
    narrow.max_epoch_s = kEpoch + 1u;
    sntp::Result window_out{};
    check("time outside window rejected",
          sntp::sync(f, "pool.ntp.org", 100u, window_out, narrow) != Status::Ok);
    check("clock unchanged after window reject",
          config::OsTimer::NowEpochSeconds() == kEpoch);

    f.udp.reset();
    f.udp.set_from(server);
    f.udp.set_on_send([&](const uint8_t* req, Size, UdpScriptSocket& s) {
        uint8_t resp[48]{};
        build_sntp_reply(resp, req, kGoodFlags, 1u, 6u, kPrecision, 0u, 0u,
                         kEpoch + 1u, true);
        s.push(resp, sizeof(resp));
    });
    check("time inside custom window accepted",
          sntp::sync(f, "pool.ntp.org", 100u, window_out, narrow) == Status::Ok);
    check("clock updated inside window",
          config::OsTimer::NowEpochSeconds() == kEpoch + 1u);

    f.udp.reset();
    f.udp.set_from(server);
    f.udp.set_on_send([&](const uint8_t* req, Size, UdpScriptSocket& s) {
        uint8_t resp[48]{};
        build_sntp_reply(resp, req, kGoodFlags, 1u, 6u, kPrecision, 0u, 0u,
                         kEpoch + 3u, true);
        put_u32(resp + 44u, 0x80000000u);
        s.push(resp, sizeof(resp));
    });
    sntp::Result frac_out{};
    check("sync with fraction",
          sntp::sync(f, "pool.ntp.org", 100u, frac_out) == Status::Ok);
    uint64_t sec = 0u;
    uint32_t ms = 0u;
    check("fraction applied as milliseconds",
          config::OsTimer::NowEpochMs(sec, ms) == Status::Ok &&
          sec == kEpoch + 3u && ms == 500u);
}

}

int main() {
    std::puts("=== network ===");
    test_socket_ipv4();
    test_mqtt();
    test_tls_layer();
    test_tls_slots_and_hosts();
    test_tls_deadline();
    test_ca_store();
    test_listener();
    test_tcp_shell();
    test_tcp_shell_security();
    test_tcp_shell_limits();
    test_http();
    test_dns();
    test_dhcp();
    test_sntp();
    std::printf("%d/%d проверок пройдено%s\n", g_total - g_failed, g_total,
                g_failed == 0 ? " — все тесты пройдены" : " — ЕСТЬ ОШИБКИ");
    return g_failed == 0 ? 0 : 1;
}
