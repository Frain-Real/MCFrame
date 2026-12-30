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
#include "hal/mock/mock_hal.hpp"
#include "os/net/sntp.hpp"
#include "os/time/rtc.hpp"
#include "os/config/time_config.hpp"

#include <cstdio>
#include <cstring>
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
        for (uint32_t i = 0u; i < connect_advance_ms; ++i) config::OsTimer::TickIsr();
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
    uint32_t connect_advance_ms = 0u;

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

class MockFactory final : public net::Factory {
public:
    Status create(net::Protocol proto, net::Socket*& out) noexcept override {
        out = (proto == net::Protocol::Tcp) ? &tcp : &udp;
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
    ScriptSocket udp;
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
    void (*on_start)(void*) = nullptr;
    void* on_start_ctx = nullptr;
    char host_name[64]{};
    uint32_t timeout_seen = 0u;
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
        out.addr[0] = 127; out.addr[1] = 0; out.addr[2] = 0; out.addr[3] = 1;
        return Status::Ok;
    }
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
    check("TLS connect", s != nullptr && s->connect(ep, 100u) == Status::Ok);
    Size sent = 0u;
    check("TLS send", s != nullptr && s->send("abc", 3u, sent) == Status::Ok && sent == 3u);
    uint8_t buf[8]{};
    Size got = 0u;
    check("TLS recv", s != nullptr && s->recv(buf, sizeof(buf), got, 100u) == Status::Ok &&
          got == 3u && buf[0] == 't' && buf[2] == 's');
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

void test_sntp() {
    std::puts("SNTP:");
    config::OsTimer::Config tc{};
    tc.min_tick_ms = 1; tc.max_tick_ms = 1000; tc.default_tick_ms = 1;
    check("timer init", config::OsTimer::Init(tc) == Status::Ok);
    rtc::SoftBackend rtc_backend;
    rtc::WallClock::instance().attach(&rtc_backend);

    MockFactory f;
    uint8_t resp[48]{};
    resp[0] = (0u << 6) | (4u << 3) | 4u;   // LI=0 VN=4 mode=server
    resp[1] = 1u;                            // stratum
    const uint32_t ntp = 2208988800u + 1767225600u;
    resp[40] = static_cast<uint8_t>(ntp >> 24);
    resp[41] = static_cast<uint8_t>(ntp >> 16);
    resp[42] = static_cast<uint8_t>(ntp >> 8);
    resp[43] = static_cast<uint8_t>(ntp);
    f.udp.push(resp, sizeof(resp));

    sntp::Result out{};
    check("query", sntp::query(f, "pool.ntp.org", 100u, out) == Status::Ok);
    check("epoch", out.epoch_seconds == 1767225600ull && out.stratum == 1u);

    f.udp.push(resp, sizeof(resp));
    check("sync", sntp::sync(f, "pool.ntp.org", 100u, out) == Status::Ok);
    check("OS time set", config::OsTimer::NowEpochSeconds() == 1767225600ull);
    check("RTC persisted", rtc_backend.valid());
}

} // namespace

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
    test_http();
    test_sntp();
    std::printf("%d/%d проверок пройдено%s\n", g_total - g_failed, g_total,
                g_failed == 0 ? " — все тесты пройдены" : " — ЕСТЬ ОШИБКИ");
    return g_failed == 0 ? 0 : 1;
}
