// os/net/tls.hpp
// ---------------------------------------------------------------------------
// TLS-слой: фабрика сокетов, которая оборачивает обычный TCP-сокет
// TlsSession-ом. Криптография и X.509 не живут в ядре: провайдер
// (mbedTLS/esp-tls/другой) реализует TlsSession, а MQTT/HTTP/SNTP продолжают
// работать через обычный net::Socket.
//
// Контракт:
//   * TlsFactoryT<Provider,N> — статический пул из N TLS-сессий;
//   * resolve() делегируется base-фабрике (DNS остаётся прежним);
//   * create(Tcp) сначала создаёт raw TCP, затем TlsSession::start();
//   * send/recv идут через session, close закрывает и TLS, и raw.
// ---------------------------------------------------------------------------
#pragma once

#include "socket.hpp"
#include "../config/time_config.hpp"

namespace embed::net {

template <Size N>
class TlsFactoryT;

struct TlsConfig {
    const uint8_t* ca = nullptr;      ///< DER/PEMM CA bundle; nullptr — системный/без проверки
    Size           ca_len = 0u;
    bool           verify = true;     ///< проверять цепочку и hostname
    const char*    alpn = nullptr;    ///< опционально, например "mqtt"
};

class TlsSession {
public:
    virtual ~TlsSession() = default;
    TlsSession(const TlsSession&) = delete;
    TlsSession& operator=(const TlsSession&) = delete;

    virtual Status start(Socket& raw, const Endpoint& remote, const char* host,
                         const TlsConfig& cfg, uint32_t timeout_ms) noexcept = 0;
    virtual Status send(const void* data, Size len, Size& sent) noexcept = 0;
    virtual Status recv(void* data, Size cap, Size& got,
                        uint32_t timeout_ms) noexcept = 0;
    virtual void close() noexcept = 0;

protected:
    TlsSession() = default;
};

class TlsProvider {
public:
    virtual ~TlsProvider() = default;
    virtual Status create(TlsSession*& out) noexcept = 0;
    virtual void release(TlsSession*) noexcept {}
};

/// TCP-сокет, у которого после connect() поверх raw-сокета поднят TLS.
class TlsSocket final : public Socket {
public:
    TlsSocket() noexcept = default;
    ~TlsSocket() noexcept override { close(); }
    TlsSocket(const TlsSocket&) = delete;
    TlsSocket& operator=(const TlsSocket&) = delete;

    Status begin(Factory& base, TlsProvider& provider, const char* host,
                 const TlsConfig& cfg) noexcept {
        base_ = &base;
        provider_ = &provider;
        cfg_ = cfg;
        set_host(host);
        tls_ = nullptr;
        raw_ = nullptr;
        connected_ = false;
        allocated_ = true;
        return Status::Ok;
    }

    Status connect(const Endpoint& remote, uint32_t timeout_ms) noexcept override {
        if (base_ == nullptr || provider_ == nullptr || !allocated_) {
            return Status::Unavailable;
        }
        reset_connection();
        const bool timed = timeout_ms != 0u && config::OsTimer::TimeAvailable();
        const uint64_t deadline = timed ? config::OsTimer::NowMs() + timeout_ms : 0u;

        Status st = base_->create(Protocol::Tcp, raw_);
        if (st != Status::Ok || raw_ == nullptr) return (st == Status::Ok) ? Status::NoMemory : st;
        uint32_t left = remaining_timeout_ms(timed, deadline, timeout_ms);
        if (timed && left == 0u) {
            raw_->close();
            raw_ = nullptr;
            return Status::Timeout;
        }
        st = raw_->connect(remote, left);
        if (st != Status::Ok) { raw_->close(); raw_ = nullptr; return st; }
        left = remaining_timeout_ms(timed, deadline, timeout_ms);
        if (timed && left == 0u) {
            raw_->close();
            raw_ = nullptr;
            return Status::Timeout;
        }
        st = provider_->create(tls_);
        if (st != Status::Ok || tls_ == nullptr) { raw_->close(); raw_ = nullptr; return (st == Status::Ok) ? Status::NoMemory : st; }
        left = remaining_timeout_ms(timed, deadline, timeout_ms);
        if (timed && left == 0u) {
            reset_connection();
            return Status::Timeout;
        }
        st = tls_->start(*raw_, remote, host_, cfg_, left);
        if (st == Status::Ok && timed &&
            remaining_timeout_ms(timed, deadline, timeout_ms) == 0u) {
            reset_connection();
            return Status::Timeout;
        }
        if (st != Status::Ok) {
            tls_->close();
            provider_->release(tls_);
            tls_ = nullptr;
            raw_->close();
            raw_ = nullptr;
            return st;
        }
        connected_ = true;
        return Status::Ok;
    }

    Status send(const void* data, Size len, Size& sent) noexcept override {
        if (!connected_ || tls_ == nullptr || raw_ == nullptr) return Status::Unavailable;
        (void)raw_;
        return tls_->send(data, len, sent);
    }

    Status recv(void* data, Size cap, Size& received,
                uint32_t timeout_ms) noexcept override {
        if (!connected_ || tls_ == nullptr) return Status::Unavailable;
        return tls_->recv(data, cap, received, timeout_ms);
    }

    Status send_to(const Endpoint&, const void*, Size, Size&) noexcept override {
        return Status::NotSupported;
    }
    Status recv_from(Endpoint&, void*, Size, Size&, uint32_t) noexcept override {
        return Status::NotSupported;
    }

    void close() noexcept override {
        reset_connection();
        allocated_ = false;
        host_bound_ = false;
        host_[0] = '\0';
    }

    bool open() const noexcept override { return connected_; }

private:
    template <Size N>
    friend class TlsFactoryT;

    static void copy_host(char* dst, Size cap, const char* src) noexcept {
        Size n = 0u;
        if (src != nullptr) {
            while (src[n] != '\0' && n + 1u < cap) {
                dst[n] = src[n];
                ++n;
            }
        }
        if (cap != 0u) dst[n] = '\0';
    }

    static uint32_t remaining_timeout_ms(bool timed, uint64_t deadline,
                                         uint32_t fallback) noexcept {
        if (!timed) return fallback;
        const uint64_t now = config::OsTimer::NowMs();
        if (now >= deadline) return 0u;
        const uint64_t left = deadline - now;
        return left > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(left);
    }

    void set_host(const char* host) noexcept {
        copy_host(host_, sizeof(host_), host);
        host_bound_ = (host != nullptr);
    }

    void reset_connection() noexcept {
        if (tls_ != nullptr) {
            tls_->close();
            if (provider_ != nullptr) provider_->release(tls_);
            tls_ = nullptr;
        }
        if (raw_ != nullptr) {
            raw_->close();
            raw_ = nullptr;
        }
        connected_ = false;
    }

    Factory*     base_ = nullptr;
    TlsProvider* provider_ = nullptr;
    Socket*      raw_ = nullptr;
    TlsSession*  tls_ = nullptr;
    TlsConfig    cfg_{};
    char         host_[128]{};
    bool         host_bound_ = false;
    bool         allocated_ = false;
    bool         connected_ = false;
};

/// Фабрика TLS-сокетов. base — DNS/raw TCP; provider — криптографический
/// backend. Пул статический; одновременно живёт не больше N соединений.
template <Size N = 2u>
class TlsFactoryT final : public Factory {
    static_assert(N >= 1u, "TLS: нужен хотя бы один слот");

public:
    TlsFactoryT(Factory& base, TlsProvider& provider) noexcept
        : base_(&base), provider_(&provider) {}

    void set_config(const TlsConfig& cfg) noexcept { cfg_ = cfg; }

    Status create(Protocol proto, Socket*& out) noexcept override {
        if (proto != Protocol::Tcp) return Status::NotSupported;
        for (Size i = 0u; i < N; ++i) {
            if (!slots_[i].allocated_) {
                const char* host = pending_valid_ ? pending_host_ : nullptr;
                const Status st = slots_[i].begin(*base_, *provider_, host, cfg_);
                if (st != Status::Ok) return st;
                pending_valid_ = false;
                out = &slots_[i];
                return Status::Ok;
            }
        }
        return Status::NoMemory;
    }

    Status resolve(const char* host, Endpoint& out) noexcept override {
        if (host == nullptr || host[0] == '\0') return Status::InvalidArg;
        bool bound = false;
        for (Size i = 0u; i < N; ++i) {
            TlsSocket& slot = slots_[i];
            if (slot.allocated_ && !slot.connected_ && !slot.host_bound_) {
                slot.set_host(host);
                pending_valid_ = false;
                bound = true;
                break;
            }
        }
        if (!bound) {
            TlsSocket::copy_host(pending_host_, sizeof(pending_host_), host);
            pending_valid_ = true;
        }
        return base_->resolve(host, out);
    }

    Factory& base() noexcept { return *base_; }
    TlsProvider& provider() noexcept { return *provider_; }

private:
    Factory*  base_ = nullptr;
    TlsProvider* provider_ = nullptr;
    TlsConfig cfg_{};
    char      pending_host_[128]{};
    bool      pending_valid_ = false;
    TlsSocket slots_[N];
};

} // namespace embed::net
