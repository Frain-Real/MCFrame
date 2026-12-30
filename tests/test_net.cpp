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
    void reset() noexcept {
        rx_len_ = tx_len_ = 0u;
        rx_pos_ = 0u;
        open_ = false;
        bound_ = false;
    }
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
    net::Endpoint peer_{};
    uint8_t bind_addr_[4]{};
    uint16_t port_ = 0u;
    bool open_ = false;
    bool bound_ = false;
    bool peer_supported_ = true;
    bool bind_supported_ = true;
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
    check("TCP console poll", port.poll());
    check("TCP shell output", sock.tx_len() > 0u && contains(sock.tx(), sock.tx_len(), "commands:"));
    sock.clear_tx();
    const uint8_t danger[] = "reboot\n";
    sock.push(danger, sizeof(danger) - 1u);
    check("TCP console poll after danger", port.poll());
    check("dangerous denied by default",
          contains(sock.tx(), sock.tx_len(), "denied") &&
          !contains(sock.tx(), sock.tx_len(), "rebooting"));
    port.detach();
}

void test_tcp_shell_security() {
    std::puts("TCP shell security:");
    MockFactory factory;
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
          contains(factory.tcp.tx(), factory.tcp.tx_len(), "OK"));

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
    test_ca_store();
    test_listener();
    test_tcp_shell();
    test_tcp_shell_security();
    test_tcp_shell_limits();
    test_http();
    test_sntp();
    std::printf("%d/%d проверок пройдено%s\n", g_total - g_failed, g_total,
                g_failed == 0 ? " — все тесты пройдены" : " — ЕСТЬ ОШИБКИ");
    return g_failed == 0 ? 0 : 1;
}
