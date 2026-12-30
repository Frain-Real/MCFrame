#include "os/net/tls_mbedtls.hpp"
#include <cstdio>

namespace {

int g_total = 0;
int g_failed = 0;

void check(const char* what, bool ok) {
    ++g_total;
    if (!ok) ++g_failed;
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
}

/// Сокет, который принимает запись TLS, но на чтение всегда отвечает Busy:
/// handshake без таймера обязан завершиться Timeout, а не крутиться вечно.
class BusySocket final : public embed::net::Socket {
public:
    embed::Status connect(const embed::net::Endpoint&, uint32_t) noexcept override {
        return embed::Status::Ok;
    }
    embed::Status send(const void*, embed::Size len,
                       embed::Size& sent) noexcept override {
        sent = len;
        return embed::Status::Ok;
    }
    embed::Status recv(void*, embed::Size, embed::Size& received,
                       uint32_t) noexcept override {
        received = 0u;
        return embed::Status::Busy;
    }
    embed::Status send_to(const embed::net::Endpoint&, const void*, embed::Size,
                          embed::Size& sent) noexcept override {
        sent = 0u;
        return embed::Status::NotSupported;
    }
    embed::Status recv_from(embed::net::Endpoint&, void*, embed::Size,
                            embed::Size& received, uint32_t) noexcept override {
        received = 0u;
        return embed::Status::NotSupported;
    }
    void close() noexcept override {}
    bool open() const noexcept override { return true; }
};

} // namespace

int main() {
    using embed::Status;
    using embed::net::Endpoint;
    using embed::net::MbedTlsProvider;
    using embed::net::MbedTlsSession;
    using embed::net::TlsConfig;
    using embed::net::TlsSession;

    MbedTlsProvider<2> provider;
    TlsSession* s = nullptr;
    check("provider create", provider.create(s) == Status::Ok && s != nullptr);
    provider.release(s);
    check("provider releases session", provider.create(s) == Status::Ok && s != nullptr);
    provider.release(s);

    check("peer close notify is Unavailable",
          MbedTlsSession::map_error(MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) ==
              Status::Unavailable);
    check("cert verify failure is PermissionDenied",
          MbedTlsSession::map_error(MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) ==
              Status::PermissionDenied);
    check("bad certificate is PermissionDenied",
          MbedTlsSession::map_error(MBEDTLS_ERR_SSL_BAD_CERTIFICATE) ==
              Status::PermissionDenied);
    check("handshake timeout maps to Timeout",
          MbedTlsSession::map_error(MBEDTLS_ERR_SSL_TIMEOUT) == Status::Timeout);
    check("want read maps to Busy",
          MbedTlsSession::map_error(MBEDTLS_ERR_SSL_WANT_READ) == Status::Busy);
    check("generic error is not NotSupported",
          MbedTlsSession::map_error(-1) != Status::NotSupported);

    BusySocket sock;
    const Endpoint remote(127, 0, 0, 1, 443);
    TlsConfig cfg{};
    cfg.verify = true;
    MbedTlsSession session;
    check("verify=true without host is rejected",
          session.start(sock, remote, nullptr, cfg, 100u) == Status::InvalidArg);
    check("verify=true with empty host is rejected",
          session.start(sock, remote, "", cfg, 100u) == Status::InvalidArg);

    cfg.verify = false;
    check("handshake with timeout_ms=0 does not spin",
          session.start(sock, remote, "example.com", cfg, 0u) == Status::Timeout);

    std::printf("mbedtls tests: %d/%d passed\n", g_total - g_failed, g_total);
    return g_failed == 0 ? 0 : 1;
}
