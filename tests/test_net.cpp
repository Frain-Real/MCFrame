// tests/test_net.cpp
// ---------------------------------------------------------------------------
// Сетевой слой: сокеты, MQTT, HTTP, SNTP. Транспорт — сценарий в памяти:
// тест подаёт РОВНО те байты, которые прислал бы сервер, и проверяет, что
// клиент сформировал корректный запрос. Так проверяется протокол, а не lwIP.
// ---------------------------------------------------------------------------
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
    void reset() noexcept { rx_len_ = tx_len_ = 0u; open_ = false; }
    void push(const void* p, Size n) noexcept {
        const auto* b = static_cast<const uint8_t*>(p);
        for (Size i = 0u; i < n && rx_len_ < sizeof(rx_); ++i) rx_[rx_len_++] = b[i];
    }
    Status connect(const net::Endpoint& ep, uint32_t) noexcept override {
        ep_ = ep;
        open_ = true;
        return Status::Ok;
    }
    Status send(const void* p, Size n, Size& sent) noexcept override {
        const auto* b = static_cast<const uint8_t*>(p);
        for (Size i = 0u; i < n && tx_len_ < sizeof(tx_); ++i) tx_[tx_len_++] = b[i];
        sent = n;
        return Status::Ok;
    }
    Status recv(void* p, Size cap, Size& got, uint32_t) noexcept override {
        got = 0u;
        if (!open_) return Status::Unavailable;
        if (rx_pos_ >= rx_len_) return Status::Timeout;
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
        port_ = port; open_ = true; return Status::Ok;
    }
    Status accept(net::Socket*& out) noexcept override {
        if (!open_) return Status::Unavailable;
        out = this;
        return Status::Ok;
    }
    void close() noexcept override { open_ = false; }
    bool open() const noexcept override { return open_; }
    uint16_t port() const noexcept { return port_; }

    Size tx_len() const noexcept { return tx_len_; }
    const uint8_t* tx() const noexcept { return tx_; }
    Size rx_len() const noexcept { return rx_len_; }
    void clear_tx() noexcept { tx_len_ = 0u; }

private:
    uint8_t rx_[4096]{};
    Size rx_len_ = 0u;
    Size rx_pos_ = 0u;
    uint8_t tx_[4096]{};
    Size tx_len_ = 0u;
    net::Endpoint ep_{};
    uint16_t port_ = 0u;
    bool open_ = false;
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
                     uint32_t) noexcept override {
        got = 0u;
        if (!open_) return Status::Unavailable;
        if (q_pos_ >= q_len_) return Status::Timeout;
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
    f.tcp.rx_len();   // no-op
    check("connect", c.connect(100u) == Status::Ok);
    check("connected", c.connected());
    check("CONNECT header", f.tcp.tx_len() > 2u && f.tcp.tx()[0] == 0x10u);

    f.tcp.clear_tx();
    const char payload[] = "hello";
    check("publish qos0", c.publish("dev/temp", payload, 5u) == Status::Ok);
    check("PUBLISH type", f.tcp.tx_len() > 2u && (f.tcp.tx()[0] & 0xF0u) == 0x30u);

    f.tcp.clear_tx();
    const uint8_t suback[] = {0x90, 0x03, 0x00, 0x01, 0x00};
    f.tcp.push(suback, sizeof(suback));
    check("subscribe", c.subscribe("dev/#") == Status::Ok);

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

    // PUBLISH QoS0, topic "dev/x", payload "42"
    const uint8_t pub[] = {0x30, 0x09, 0x00, 0x05, 'd', 'e', 'v', '/', 'x', '4', '2'};
    f.tcp.push(pub, sizeof(pub));
    check("poll publish", c.poll(100u) == Status::Ok);
    check("message count", ctx.count == 1);
    check("topic", std::strcmp(ctx.topic, "dev/x") == 0);
    check("payload", ctx.len == 2u && ctx.body[0] == '4' && ctx.body[1] == '2');

    f.tcp.clear_tx();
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

    // Incoming QoS2: PUBLISH не отдаётся до PUBREL.
    ctx.count = 0;
    const uint8_t q2pub[] = {0x34, 0x0B, 0x00, 0x05, 'd','e','v','/','x',
                             0x00, 0x07, '4','2'};
    f.tcp.push(q2pub, sizeof(q2pub));
    check("incoming qos2 stored", c.poll(100u) == Status::Ok && ctx.count == 0);
    const uint8_t q2rel[] = {0x62, 0x02, 0x00, 0x07};
    f.tcp.push(q2rel, sizeof(q2rel));
    check("incoming qos2 released", c.poll(100u) == Status::Ok && ctx.count == 1);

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
}


class FakeTlsSession final : public TlsSession {
public:
    Status start(Socket&, const Endpoint&, const char* host,
                 const TlsConfig&, uint32_t) noexcept override {
        host_seen = host != nullptr;
        active = true;
        return Status::Ok;
    }
    Status send(const void* data, Size len, Size& sent) noexcept override {
        if (!active) return Status::Unavailable;
        sent = len;
        last_len = len;
        if (data != nullptr && len > 0u) last_byte = static_cast<const uint8_t*>(data)[len - 1u];
        return Status::Ok;
    }
    Status recv(void* data, Size cap, Size& got, uint32_t) noexcept override {
        if (!active) return Status::Unavailable;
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
    Size last_len = 0u;
    uint8_t last_byte = 0u;
};

class FakeTlsProvider final : public TlsProvider {
public:
    Status create(TlsSession*& out) noexcept override {
        if (used) return Status::NoMemory;
        used = true;
        out = &session;
        return Status::Ok;
    }
    void release(TlsSession*) noexcept override { used = false; }
    FakeTlsSession session;
    bool used = false;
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
    check("TLS connect", s != nullptr && s->connect(ep, 100u) == Status::Ok);
    Size sent = 0u;
    check("TLS send", s != nullptr && s->send("abc", 3u, sent) == Status::Ok && sent == 3u);
    uint8_t buf[8]{};
    Size got = 0u;
    check("TLS recv", s != nullptr && s->recv(buf, sizeof(buf), got, 100u) == Status::Ok &&
          got == 3u && buf[0] == 't' && buf[2] == 's');
    s->close();
    check("TLS released", !provider.used);
}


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

void test_tcp_shell() {
    std::puts("Shell over TCP:");
    ScriptSocket sock;
    Endpoint ep{127,0,0,1,4444};
    check("socket connect", sock.connect(ep, 100u) == Status::Ok);
    shell::Console console;
    shell::TcpConsole port;
    port.attach(sock, console);
    const uint8_t cmd[] = "help\n";
    sock.push(cmd, sizeof(cmd) - 1u);
    port.poll();
    check("TCP shell output", sock.tx_len() > 0u && contains(sock.tx(), sock.tx_len(), "commands:"));
    port.detach();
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

    check("HTTPS rejected", c.get(f, "https://example.com/", r) == Status::NotSupported);

    // chunked body.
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

    fresh();
    sends = 0;
    f.udp.set_on_send([&](const uint8_t* req, Size n, UdpScriptSocket& s) {
        ++sends;
        uint8_t resp[340]{};
        const Size rn = build_dhcp_reply(resp, sizeof(resp), req, n, 2u,
                                         ip, server, mac, true, 0u);
        s.push(resp, rn);
    });
    lease = DhcpLease{};
    check("DHCP OFFER alone not accepted",
          client.acquire(f.udp, mac, lease, 100u) != Status::Ok);
    check("DHCP REQUEST sent after OFFER", sends == 2);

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
}

} // namespace

int main() {
    std::puts("=== network ===");
    test_socket_ipv4();
    test_mqtt();
    test_tls_layer();
    test_ca_store();
    test_listener();
    test_tcp_shell();
    test_http();
    test_dns();
    test_dhcp();
    test_sntp();
    std::printf("%d/%d проверок пройдено%s\n", g_total - g_failed, g_total,
                g_failed == 0 ? " — все тесты пройдены" : " — ЕСТЬ ОШИБКИ");
    return g_failed == 0 ? 0 : 1;
}
