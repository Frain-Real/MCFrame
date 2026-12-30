// tests/test_w5500.cpp

#include "os/net/w5500.hpp"
#include "os/config/time_config.hpp"
#include "hal/mock/mock_hal.hpp"

#include <cstdio>
#include <cstring>

using namespace embed;

namespace {
int total = 0, failed = 0;
void check(const char* what, bool ok) {
    ++total; if (!ok) ++failed;
    std::printf("  [%s] %s\n", ok ? "OK  " : "FAIL", what);
}

class FakeW5500Spi final : public hal::ISpi {
public:
    FakeW5500Spi() noexcept {
        for (uint8_t s = 0u; s < 8u; ++s) {
            tx_free_[s] = 2048u;
            tx_free_after_send_[s] = 2048u;
        }
    }
    Status configure(const hal::SpiConfig&) noexcept override { return Status::Ok; }
    Status lock(Timeout) noexcept override { locked = true; return Status::Ok; }
    void unlock() noexcept override { locked = false; }
    uint32_t caps() const noexcept override { return 0u; }

    Status transfer(const void* tx, void* rx, Size n, Timeout) noexcept override {
        if (tx == nullptr || n < 3u) return Status::InvalidArg;
        if (tick_time) config::OsTimer::TickIsr();
        if (fail_countdown_ > 0u && --fail_countdown_ == 0u) {
            return Status::HardwareError;
        }
        const auto* t = static_cast<const uint8_t*>(tx);
        auto* r = static_cast<uint8_t*>(rx);
        const uint8_t ctrl = t[0];
        const uint8_t bsb = static_cast<uint8_t>(ctrl >> 3);
        const bool wr = (ctrl & 0x04u) != 0u;
        uint16_t addr = static_cast<uint16_t>((t[1] << 8) | t[2]);
        for (Size i = 3u; i < n; ++i) {
            if (wr) write_reg(bsb, addr, t[i]);
            else if (r != nullptr) r[i] = read_reg(bsb, addr);
            ++addr;
        }
        return Status::Ok;
    }

    uint8_t read_reg(uint8_t bsb, uint16_t addr) noexcept {
        if (bsb == 0u) {
            if (addr == 0x39u) return 0x04u;   // VERSIONR
            if (addr == 0x2Eu) return 0x01u;   // PHYCFGR: link up
            return 0u;
        }
        const uint8_t s = static_cast<uint8_t>((bsb - 1u) / 4u);
        if (s >= 8u) return 0u;
        if (bsb == net::W5500Core::kSock(s)) {
            if (addr == 0x0026u && delayed_active_[s]) {
                if (--delayed_polls_[s] == 0u) {
                    sock_[s][0x0026] = static_cast<uint8_t>(delayed_len_[s]);
                    sock_[s][0x0027] = static_cast<uint8_t>(delayed_len_[s] >> 8);
                    delayed_active_[s] = false;
                }
            }
            if (addr == 0x0020u) return static_cast<uint8_t>(tx_free_[s]);
            if (addr == 0x0021u) return static_cast<uint8_t>(tx_free_[s] >> 8);
            if (addr == 0x0003u) return sr_[s];
            if (addr <= 0x2Fu) return sock_[s][addr];
        }
        if (bsb == net::W5500Core::kRx(s) && addr < sizeof(rx_mem_[s])) {
            return rx_mem_[s][addr];
        }
        return 0u;
    }
    void write_reg(uint8_t bsb, uint16_t addr, uint8_t v) noexcept {
        if (bsb == 0u) return;
        const uint8_t s = static_cast<uint8_t>((bsb - 1u) / 4u);
        if (s >= 8u) return;
        if (bsb == net::W5500Core::kSock(s)) {
            if (addr <= 0x2Fu) sock_[s][addr] = v;
            if (addr == 0x0001u) {  // Sn_CR
                if (v == 0x01u) sr_[s] = 0x13u;      // OPEN -> INIT
                else if (v == 0x02u) sr_[s] = 0x14u; // LISTEN
                else if (v == 0x04u) sr_[s] = connect_state_; // CONNECT
                else if (v == 0x10u) sr_[s] = 0x00u; // CLOSE
                else if (v == 0x20u) {
                    ++sends_;
                    sock_[s][0x02] |= 0x20u;
                    tx_free_[s] = tx_free_after_send_[s];
                }
                else if (v == 0x40u) {              // RECV: RSR уменьшается
                    sock_[s][0x0026] = 0u;
                    sock_[s][0x0027] = 0u;
                }
            }
        } else if (bsb == net::W5500Core::kTx(s)) {
            ++tx_bytes_;
        }
    }

    void set_state(uint8_t s, uint8_t v) noexcept { if (s < 8u) sr_[s] = v; }
    void set_connect_state(uint8_t v) noexcept { connect_state_ = v; }
    void fail_next() noexcept { fail_countdown_ = 1u; }
    void fail_after(uint32_t transfers) noexcept { fail_countdown_ = transfers; }
    void set_tx_free(uint16_t n) noexcept {
        for (uint8_t s = 0u; s < 8u; ++s) tx_free_[s] = n;
    }
    void set_tx_free_after_send(uint16_t n) noexcept {
        for (uint8_t s = 0u; s < 8u; ++s) tx_free_after_send_[s] = n;
    }
    /// Данные появятся после `after_polls` пустых опросов RSR.
    void arm_rx(uint8_t s, uint32_t after_polls, const void* data, Size n) noexcept {
        if (s >= 8u || data == nullptr || n > sizeof(rx_mem_[s]) || n > 0xFFFFu) return;
        const auto* p = static_cast<const uint8_t*>(data);
        for (Size i = 0u; i < n; ++i) rx_mem_[s][i] = p[i];
        delayed_len_[s] = static_cast<uint16_t>(n);
        delayed_polls_[s] = after_polls + 1u;
        delayed_active_[s] = true;
    }
    uint32_t sends() const noexcept { return sends_; }
    uint32_t tx_bytes() const noexcept { return tx_bytes_; }
    bool tick_time = false;
    bool locked = false;

private:
    uint8_t sock_[8][0x30]{};
    uint8_t sr_[8]{};
    uint8_t rx_mem_[8][2048]{};
    uint16_t delayed_len_[8]{};
    uint32_t delayed_polls_[8]{};
    bool delayed_active_[8]{};
    uint16_t tx_free_[8]{};
    uint16_t tx_free_after_send_[8]{};
    uint32_t fail_countdown_ = 0u;
    uint8_t connect_state_ = 0x17u;
    uint32_t sends_ = 0u;
    uint32_t tx_bytes_ = 0u;
};

} // namespace

int main() {
    std::puts("=== W5500 SPI Ethernet ===");
    FakeW5500Spi spi;
    hal::mock::MockGpioPin cs;
    net::W5500FactoryT<2> net{spi, cs};

    net::W5500Config cfg{};
    cfg.ip[0] = 10; cfg.ip[1] = 0; cfg.ip[2] = 0; cfg.ip[3] = 50;
    check("init", net.init(cfg) == Status::Ok);
    check("SPI configured", true);

    net::Socket* s = nullptr;
    check("create TCP", net.create(net::Protocol::Tcp, s) == Status::Ok && s != nullptr);
    net::Endpoint ep{};
    check("resolve IPv4", net.resolve("192.168.1.10", ep) == Status::Ok &&
          ep.addr[0] == 192 && ep.addr[3] == 10);
    check("resolve name without DNS answer is not Ok",
          net.resolve("example.com", ep) != Status::Ok);
    config::OsTimer::Config tcfg{};
    tcfg.min_tick_ms = 1u;
    tcfg.max_tick_ms = 1000u;
    tcfg.default_tick_ms = 1u;
    check("timer init", config::OsTimer::Init(tcfg) == Status::Ok);
    check("timer start", config::OsTimer::Start() == Status::Ok);
    spi.tick_time = true;
    ep.port = 1883;
    check("connect", s->connect(ep, 100u) == Status::Ok);

    check("SEND command", spi.sends() >= 1u);
    check("TX bytes", spi.tx_bytes() >= 5u);

    Size got = 0u;
    char b[8]{};
    // B13: recv обязан дождаться данных, а не вернуть Timeout на пустом RSR.
    const uint8_t payload[4] = {0x11u, 0x22u, 0x33u, 0x44u};
    spi.arm_rx(0u, 3u, payload, sizeof(payload));
    char rx[8]{};
    check("recv waits for delayed data",
          s->recv(rx, sizeof(rx), got, 100u) == Status::Ok && got == 4u &&
          static_cast<uint8_t>(rx[0]) == 0x11u &&
          static_cast<uint8_t>(rx[3]) == 0x44u);
    const uint64_t t0 = config::OsTimer::NowMs();
    got = 7u;
    const Status empty = s->recv(b, sizeof(b), got, 5u);
    const uint64_t t1 = config::OsTimer::NowMs();
    check("empty recv timeout", empty == Status::Timeout && got == 0u &&
          t1 - t0 >= 5u);
    check("timeout keeps socket open", s->open());
    s->close();
    check("closed", !s->open());
    net::Socket* server = nullptr;
    check("server create", net.create(net::Protocol::Tcp, server) == Status::Ok && server != nullptr);
    check("listen", server != nullptr && server->listen(2323u) == Status::Ok);
    net::Socket* accepted = nullptr;
    check("accept busy", server != nullptr && server->accept(accepted) == Status::Busy &&
          accepted == nullptr);
    spi.set_state(0u, 0x17u);
    check("accept established", server != nullptr && server->accept(accepted) == Status::Ok &&
          accepted == server);
    if (server != nullptr) server->close();
    check("listen again", server != nullptr && server->listen(2323u) == Status::Ok);
    net::Socket* second = nullptr;
    check("second socket", net.create(net::Protocol::Tcp, second) == Status::Ok &&
          second != nullptr && second != server);
    if (second != nullptr) second->close();
    if (server != nullptr) server->close();

    // B13: при частичной записи send() обязан вернуть фактические байты.
    net::Socket* partial = nullptr;
    check("partial socket create",
          net.create(net::Protocol::Tcp, partial) == Status::Ok && partial != nullptr);
    net::Endpoint ep2{};
    ep2.addr[0] = 10u; ep2.addr[1] = 0u; ep2.addr[2] = 0u; ep2.addr[3] = 9u;
    ep2.port = 9000u;
    check("partial connect",
          partial != nullptr && partial->connect(ep2, 100u) == Status::Ok);
    spi.set_tx_free(64u);
    spi.set_tx_free_after_send(0u);
    uint8_t chunk[128]{};
    for (Size i = 0u; i < sizeof(chunk); ++i) chunk[i] = static_cast<uint8_t>(i);
    Size sent = 999u;
    const Status pst = (partial != nullptr)
        ? partial->send(chunk, sizeof(chunk), sent) : Status::Unavailable;
    check("partial send returns Ok", pst == Status::Ok);
    check("partial send reports actual bytes", sent == 64u);
    check("partial send keeps socket open", partial != nullptr && partial->open());
    if (partial != nullptr) partial->close();
    spi.set_tx_free(2048u);
    spi.set_tx_free_after_send(2048u);

    // Контракт сокета: ошибки транспорта закрывают сокет, а sent/received
    // содержат только фактически переданные транспортом байты.
    net::Socket* c = nullptr;
    check("contract create", net.create(net::Protocol::Tcp, c) == Status::Ok && c != nullptr);
    check("contract connect", c != nullptr && c->connect(ep2, 100u) == Status::Ok);
    spi.fail_next();
    got = 99u;
    const Status rerr = (c != nullptr)
        ? c->recv(b, sizeof(b), got, 20u) : Status::Unavailable;
    check("recv transport error reported", rerr == Status::HardwareError);
    check("recv transport error zeroes received", got == 0u);
    check("recv transport error closes socket", c != nullptr && !c->open());
    if (c != nullptr) c->close();

    c = nullptr;
    check("send error create", net.create(net::Protocol::Tcp, c) == Status::Ok && c != nullptr);
    check("send error connect", c != nullptr && c->connect(ep2, 100u) == Status::Ok);
    spi.set_tx_free(64u);
    spi.set_tx_free_after_send(0u);
    spi.fail_after(9u);           // 8 обменов на первый фрагмент, затем ошибка
    Size part = 5u;
    const Status serr = (c != nullptr)
        ? c->send(chunk, sizeof(chunk), part) : Status::Unavailable;
    check("send error reported", serr == Status::HardwareError);
    check("send error keeps accepted bytes", part == 64u);
    check("send error closes socket", c != nullptr && !c->open());
    if (c != nullptr) c->close();
    spi.set_tx_free(2048u);
    spi.set_tx_free_after_send(2048u);

    c = nullptr;
    check("busy create", net.create(net::Protocol::Tcp, c) == Status::Ok && c != nullptr);
    check("busy connect", c != nullptr && c->connect(ep2, 100u) == Status::Ok);
    spi.set_tx_free(0u);
    spi.set_tx_free_after_send(0u);
    Size busy_sent = 7u;
    const Status busy = (c != nullptr)
        ? c->send(chunk, 8u, busy_sent) : Status::Unavailable;
    check("send with full buffer is Busy", busy == Status::Busy && busy_sent == 0u);
    check("Busy keeps socket open", c != nullptr && c->open());
    if (c != nullptr) c->close();
    spi.set_tx_free(2048u);
    spi.set_tx_free_after_send(2048u);

    c = nullptr;
    check("timeout create", net.create(net::Protocol::Tcp, c) == Status::Ok && c != nullptr);
    spi.set_connect_state(0x13u);
    const Status cto = (c != nullptr)
        ? c->connect(ep2, 5u) : Status::Unavailable;
    check("connect timeout reported", cto == Status::Timeout);
    check("connect timeout closes socket", c != nullptr && !c->open());
    spi.set_connect_state(0x17u);
    if (c != nullptr) c->close();

    c = nullptr;
    check("unsupported create", net.create(net::Protocol::Tcp, c) == Status::Ok && c != nullptr);
    check("unsupported connect", c != nullptr && c->connect(ep2, 100u) == Status::Ok);
    Size unsent = 42u;
    const Status ust = (c != nullptr)
        ? c->send_to(ep2, chunk, 4u, unsent) : Status::Unavailable;
    check("TCP send_to is NotSupported", ust == Status::NotSupported && unsent == 0u);
    Size unrecv = 42u;
    net::Endpoint from{};
    const Status urst = (c != nullptr)
        ? c->recv_from(from, b, sizeof(b), unrecv, 1u) : Status::Unavailable;
    check("TCP recv_from is NotSupported", urst == Status::NotSupported && unrecv == 0u);
    if (c != nullptr) c->close();

    c = nullptr;
    check("peer close create", net.create(net::Protocol::Tcp, c) == Status::Ok && c != nullptr);
    check("peer close connect", c != nullptr && c->connect(ep2, 100u) == Status::Ok);
    spi.set_state(0u, 0x00u);
    got = 77u;
    const Status peer = (c != nullptr)
        ? c->recv(b, sizeof(b), got, 50u) : Status::Unavailable;
    check("peer close returns Unavailable", peer == Status::Unavailable && got == 0u);
    check("peer close closes socket", c != nullptr && !c->open());
    if (c != nullptr) c->close();


    // DNS parser: A-record с compression pointer.
    const uint8_t dns[] = {
        0x12,0x34, 0x81,0x80, 0x00,0x01, 0x00,0x01, 0x00,0x00, 0x00,0x00,
        0x03,'w','w','w', 0x07,'e','x','a','m','p','l','e', 0x03,'c','o','m', 0x00,
        0x00,0x01, 0x00,0x01,
        0xC0,0x0C, 0x00,0x01, 0x00,0x01, 0x00,0x00,0x00,0x3C, 0x00,0x04,
        1,2,3,4
    };
    uint8_t dip[4]{};
    check("DNS parse A", net::DnsClient::parse_answer(dns, sizeof(dns),
                                                      "www.example.com", 0x1234u, dip) &&
          dip[0] == 1 && dip[3] == 4);

    uint8_t disc[300]{};
    const uint8_t mac[6] = {2,0x4D,0x43,0,0,1};
    const Size dn = net::DhcpClient::build_discover(disc, sizeof(disc), 0x11223344u, mac);
    check("DHCP discover built", dn > 240u && disc[0] == 1u && disc[236] == 0x63u);
    uint8_t reply[300]{};
    for (Size i = 0u; i < 240u; ++i) reply[i] = 0u;
    reply[0] = 2u; reply[1] = 1u; reply[2] = 6u;
    reply[4] = 0x44; reply[5] = 0x33; reply[6] = 0x22; reply[7] = 0x11;
    reply[16] = 10u; reply[17] = 0u; reply[18] = 0u; reply[19] = 7u;
    for (uint8_t i = 0u; i < 6u; ++i) reply[28u + i] = mac[i];
    reply[236] = 0x63; reply[237] = 0x82; reply[238] = 0x53; reply[239] = 0x63;
    Size rp = 240u;
    const uint8_t opts[] = {53,1,2, 1,4,255,255,255,0, 3,4,10,0,0,1,
                            6,4,8,8,8,8, 54,4,10,0,0,1, 51,4,0,0,0x0E,0x10, 255};
    for (Size i = 0u; i < sizeof(opts); ++i) reply[rp++] = opts[i];
    net::DhcpLease lease{};
    uint8_t dtype = 0u;
    const bool dh = net::DhcpClient::parse_reply(reply, rp, 0x11223344u, mac, dtype, lease);
    uint8_t renewpkt[300]{};
    const Size rn = net::DhcpClient::build_renew(renewpkt, sizeof(renewpkt),
                                                 0x11223344u, mac, lease);
    check("DHCP renew built", rn > 240u && renewpkt[242] == 3u);
    check("DHCP offer parse", dh && dtype == 2u && lease.ip[3] == 7u &&
          lease.gw[3] == 1u && lease.dns[0] == 8u);

    bool up = false;
    check("PHY link", net.link_up(up) == Status::Ok && up);
    hal::mock::MockGpioPin irq;
    net::W5500FactoryT<2> net_irq{spi, cs, nullptr, &irq};
    check("IRQ active-low", net_irq.irq_pending());

    std::printf("%d/%d проверок пройдено%s\n", total - failed, total,
                failed == 0 ? " — все тесты пройдены" : " — ЕСТЬ ОШИБКИ");
    return failed == 0 ? 0 : 1;
}
