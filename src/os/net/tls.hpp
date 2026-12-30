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
    using HostLookup = bool (*)(void* ctx, const TlsSocket* owner,
                                const Endpoint& remote, char* out, Size cap) noexcept;
    using HostRelease = void (*)(void* ctx, const TlsSocket* owner) noexcept;

    TlsSocket() noexcept = default;
    ~TlsSocket() noexcept override { close(); }
    TlsSocket(const TlsSocket&) = delete;
    TlsSocket& operator=(const TlsSocket&) = delete;

    Status begin(Factory& base, TlsProvider& provider, const char* host,
                 const TlsConfig& cfg, HostLookup host_lookup = nullptr,
                 void* host_lookup_ctx = nullptr,
                 HostRelease host_release = nullptr,
                 void* host_release_ctx = nullptr) noexcept {
        base_ = &base;
        provider_ = &provider;
        cfg_ = cfg;
        set_host(host);
        explicit_host_ = (host != nullptr);
        host_lookup_ = host_lookup;
        host_lookup_ctx_ = host_lookup_ctx;
        host_release_ = host_release;
        host_release_ctx_ = host_release_ctx;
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
        // Имя хоста привязывается к сокету до handshake и живёт до close():
        // неудачный handshake и повторный connect() без resolve() его не теряют.
        if (!explicit_host_ && !host_bound_ && host_lookup_ != nullptr) {
            char bound[sizeof(host_)]{};
            if (host_lookup_(host_lookup_ctx_, this, remote, bound, sizeof(bound))) {
                set_host(bound);
            }
        }
        if (cfg_.verify && !host_bound_) return Status::InvalidArg;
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
        const char* host = host_bound_ ? host_ : nullptr;
        st = tls_->start(*raw_, remote, host, cfg_, left);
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
        sent = 0u;
        if (!connected_ || tls_ == nullptr || raw_ == nullptr) return Status::Unavailable;
        (void)raw_;
        const Status st = tls_->send(data, len, sent);
        if (st != Status::Ok) sent = 0u;
        return st;
    }

    Status recv(void* data, Size cap, Size& received,
                uint32_t timeout_ms) noexcept override {
        received = 0u;
        if (!connected_ || tls_ == nullptr) return Status::Unavailable;
        const Status st = tls_->recv(data, cap, received, timeout_ms);
        if (st != Status::Ok) received = 0u;
        return st;
    }

    Status send_to(const Endpoint&, const void*, Size, Size&) noexcept override {
        return Status::NotSupported;
    }
    Status recv_from(Endpoint&, void*, Size, Size&, uint32_t) noexcept override {
        return Status::NotSupported;
    }

    void close() noexcept override {
        reset_connection();
        if (host_release_ != nullptr) {
            host_release_(host_release_ctx_, this);
        }
        allocated_ = false;
        host_bound_ = false;
        explicit_host_ = false;
        host_lookup_ = nullptr;
        host_lookup_ctx_ = nullptr;
        host_release_ = nullptr;
        host_release_ctx_ = nullptr;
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
        host_bound_ = (host != nullptr && host[0] != '\0');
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
    bool         explicit_host_ = false;
    HostLookup   host_lookup_ = nullptr;
    void*        host_lookup_ctx_ = nullptr;
    HostRelease  host_release_ = nullptr;
    void*        host_release_ctx_ = nullptr;
    bool         allocated_ = false;
    bool         connected_ = false;
};

/// Фабрика TLS-сокетов: base — DNS/raw TCP, provider — крипто-backend, пул на N сессий.
template <Size N = 2u>
class TlsFactoryT final : public Factory {
    static_assert(N >= 1u, "TLS: нужен хотя бы один слот");
    static constexpr Size kHostBindings = N + 2u;

public:
    TlsFactoryT(Factory& base, TlsProvider& provider) noexcept
        : base_(&base), provider_(&provider) {}

    void set_config(const TlsConfig& cfg) noexcept { cfg_ = cfg; }

    Status create(Protocol proto, Socket*& out) noexcept override {
        if (proto != Protocol::Tcp) return Status::NotSupported;
        for (Size i = 0u; i < N; ++i) {
            if (!slots_[i].allocated_) {
                const Status st = slots_[i].begin(
                    *base_, *provider_, nullptr, cfg_,
                    &TlsFactoryT::host_lookup_cb, this,
                    &TlsFactoryT::host_release_cb, this);
                if (st != Status::Ok) return st;
                out = &slots_[i];
                return Status::Ok;
            }
        }
        return Status::NoMemory;
    }

    Status resolve(const char* host, Endpoint& out) noexcept override {
        if (host == nullptr || host[0] == '\0') return Status::InvalidArg;
        Endpoint resolved = out;
        const Status st = base_->resolve(host, resolved);
        if (st != Status::Ok) return st;
        out = resolved;
        add_binding(resolved.addr, resolved.port, host);
        return Status::Ok;
    }

    Factory& base() noexcept { return *base_; }
    TlsProvider& provider() noexcept { return *provider_; }

private:
    struct HostBinding {
        uint8_t addr[4]{};
        uint16_t port = 0u;
        char host[128]{};
        const TlsSocket* owner = nullptr;
    };

    static bool host_lookup_cb(void* ctx, const TlsSocket* owner,
                               const Endpoint& remote, char* out,
                               Size cap) noexcept {
        auto* self = static_cast<TlsFactoryT*>(ctx);
        return self->claim_host(owner, remote, out, cap);
    }

    static void host_release_cb(void* ctx, const TlsSocket* owner) noexcept {
        auto* self = static_cast<TlsFactoryT*>(ctx);
        self->release_host(owner);
    }

    void add_binding(const uint8_t addr[4], uint16_t port, const char* host) noexcept {
        // Один адрес может соответствовать нескольким именам (виртуальный хостинг):
        // храним очередь привязок и отдаём её подключениям в порядке resolve().
        Size count = 0u;
        while (count < kHostBindings && bindings_[count].host[0] != '\0') ++count;
        if (count == kHostBindings) {
            // Вытесняем самую старую свободную привязку: занятые сокетом имена
            // не трогаем, иначе два endpoint с разными именами перепутаются.
            Size victim = kHostBindings;
            for (Size i = 0u; i < kHostBindings; ++i) {
                if (bindings_[i].owner == nullptr) { victim = i; break; }
            }
            if (victim == kHostBindings) return;
            remove_binding(victim);
            count = kHostBindings - 1u;
        }
        HostBinding& b = bindings_[count];
        b = HostBinding{};
        for (Size i = 0u; i < 4u; ++i) b.addr[i] = addr[i];
        b.port = port;
        TlsSocket::copy_host(b.host, sizeof(b.host), host);
        b.owner = nullptr;
    }

    void remove_binding(Size index) noexcept {
        for (Size i = index; i + 1u < kHostBindings; ++i) bindings_[i] = bindings_[i + 1u];
        bindings_[kHostBindings - 1u] = HostBinding{};
    }

    bool claim_host(const TlsSocket* owner, const Endpoint& remote,
                    char* out, Size cap) noexcept {
        if (owner == nullptr) return false;
        Size found = kHostBindings;
        // Сначала точное совпадение endpoint (адрес+порт), затем только адрес.
        for (Size i = 0u; i < kHostBindings; ++i) {
            if (bindings_[i].host[0] == '\0') break;
            if (bindings_[i].owner != nullptr) continue;
            if (bindings_[i].port == remote.port &&
                bindings_[i].addr[0] == remote.addr[0] &&
                bindings_[i].addr[1] == remote.addr[1] &&
                bindings_[i].addr[2] == remote.addr[2] &&
                bindings_[i].addr[3] == remote.addr[3]) {
                found = i;
                break;
            }
        }
        if (found == kHostBindings) {
            for (Size i = 0u; i < kHostBindings; ++i) {
                if (bindings_[i].host[0] == '\0') break;
                if (bindings_[i].owner != nullptr) continue;
                if (bindings_[i].addr[0] == remote.addr[0] &&
                    bindings_[i].addr[1] == remote.addr[1] &&
                    bindings_[i].addr[2] == remote.addr[2] &&
                    bindings_[i].addr[3] == remote.addr[3]) {
                    found = i;
                    break;
                }
            }
        }
        if (found == kHostBindings) return false;
        TlsSocket::copy_host(out, cap, bindings_[found].host);
        bindings_[found].owner = owner;
        return true;
    }

    void release_host(const TlsSocket* owner) noexcept {
        if (owner == nullptr) return;
        for (Size i = 0u; i < kHostBindings; ++i) {
            if (bindings_[i].host[0] == '\0') break;
            if (bindings_[i].owner == owner) {
                remove_binding(i);
                return;
            }
        }
    }

    Factory*  base_ = nullptr;
    TlsProvider* provider_ = nullptr;
    TlsConfig cfg_{};
    HostBinding bindings_[kHostBindings]{};
    TlsSocket slots_[N];
};

} // namespace embed::net
