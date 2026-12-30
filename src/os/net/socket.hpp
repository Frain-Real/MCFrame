#pragma once

#include "../common.hpp"
#include "../config/time_config.hpp"

namespace embed::net {

/// IPv4-адрес + порт. DNS выполняет Factory::resolve.
struct Endpoint {
    uint8_t  addr[4] = {0, 0, 0, 0};
    uint16_t port    = 0u;

    constexpr Endpoint() noexcept = default;
    constexpr Endpoint(uint8_t a, uint8_t b, uint8_t c, uint8_t d,
                       uint16_t p) noexcept
        : addr{a, b, c, d}, port(p) {}
};

enum class Protocol : uint8_t { Tcp = 0u, Udp = 1u };

/// Единый дедлайн ожидающих операций сокета: мс по таймеру ОС, иначе запас
/// опросов (1 на мс), чтобы драйвер не мог зависнуть.
class SocketDeadline {
public:
    explicit SocketDeadline(uint32_t timeout_ms) noexcept
        : timeout_ms_(timeout_ms),
          timed_(config::OsTimer::TimeAvailable()),
          start_(timed_ ? config::OsTimer::NowMs() : 0u),
          guard_(timeout_ms == 0u ? 1u : timeout_ms) {}

    /// timeout_ms == 0 — один неблокирующий опрос.
    bool expired() noexcept {
        if (timeout_ms_ == 0u) return true;
        if (timed_) {
            return config::OsTimer::NowMs() - start_ >= timeout_ms_;
        }
        if (guard_ > 0u) --guard_;
        return guard_ == 0u;
    }

private:
    uint32_t timeout_ms_;
    bool timed_;
    uint64_t start_;
    uint32_t guard_;
};

/// Один открытый сокет. TCP — connect/send/recv, UDP — send_to/recv_from;
/// неподдержанная операция возвращает NotSupported.
/// Контракт (эталон — W5500): sent/received заполняются реально переданными
/// байтами; Timeout — только по истечении timeout_ms (0 — один неблокирующий
/// опрос), recv при Timeout не закрывает сокет; send допускает частичную запись
/// (Ok, sent <= len; sent == 0 только при len == 0), нет прогресса — Busy/Timeout;
/// фатальная ошибка или закрытие → closed (recv: Unavailable, received == 0);
/// неудачный connect и таймаут SEND закрывают сокет, таймаут recv и Busy — нет.
class Socket {
public:
    virtual ~Socket() = default;

    /// Открыть TCP-соединение. Для UDP может быть no-op.
    virtual Status connect(const Endpoint& remote, uint32_t timeout_ms) noexcept = 0;
    virtual Status send(const void* data, Size len, Size& sent) noexcept = 0;
    virtual Status recv(void* data, Size cap, Size& received,
                        uint32_t timeout_ms) noexcept = 0;
    virtual Status send_to(const Endpoint& remote, const void* data, Size len,
                           Size& sent) noexcept = 0;
    virtual Status recv_from(Endpoint& remote, void* data, Size cap,
                             Size& received, uint32_t timeout_ms) noexcept = 0;
    virtual void close() noexcept = 0;
    virtual bool open() const noexcept = 0;

    /// TCP-сервер: перевести сокет в LISTEN. По умолчанию не поддержано.
    virtual Status listen(uint16_t) noexcept { return Status::NotSupported; }
    /// Слушать только заданный локальный IPv4; по умолчанию NotSupported
    /// (молча подменять на INADDR_ANY нельзя).
    virtual Status listen_on(uint16_t, const uint8_t[4]) noexcept {
        return Status::NotSupported;
    }
    /// Принять соединение. out — сокет из пула фабрики.
    virtual Status accept(Socket*& out) noexcept {
        (void)out;
        return Status::NotSupported;
    }
    /// Адрес удалённой стороны (для фильтрации клиентов сервером).
    virtual Status peer(Endpoint& out) const noexcept {
        out = Endpoint{};
        return Status::NotSupported;
    }

protected:
    Socket() = default;
};

/// Фабрика сокетов/резолвер; пул статический, объект живёт до close().
class Factory {
public:
    virtual ~Factory() = default;
    virtual Status create(Protocol proto, Socket*& out) noexcept = 0;
    /// Разрешить имя/IP в Endpoint (порт задаёт вызывающий).
    virtual Status resolve(const char* host, Endpoint& out) noexcept = 0;
};

/// Слушающий TCP-сокет; владеет одним Socket из пула, close()/rearm() его пересоздают.
class Listener {
public:
    Listener() noexcept = default;
    Listener(const Listener&) = delete;
    Listener& operator=(const Listener&) = delete;
    ~Listener() noexcept { close(); }

    Status open(Factory& factory, uint16_t port) noexcept {
        return open(factory, port, nullptr);
    }

    /// Открыть на конкретном локальном адресе; без bind — NotSupported.
    Status open(Factory& factory, uint16_t port, const uint8_t bind_addr[4]) noexcept {
        close();
        factory_ = &factory;
        port_ = port;
        has_bind_ = (bind_addr != nullptr);
        if (has_bind_) {
            for (uint8_t i = 0u; i < 4u; ++i) bind_addr_[i] = bind_addr[i];
        } else {
            for (uint8_t i = 0u; i < 4u; ++i) bind_addr_[i] = 0u;
        }
        Status st = factory.create(Protocol::Tcp, socket_);
        if (st != Status::Ok || socket_ == nullptr) {
            socket_ = nullptr;
            return (st == Status::Ok) ? Status::NoMemory : st;
        }
        st = has_bind_ ? socket_->listen_on(port, bind_addr_) : socket_->listen(port);
        if (st != Status::Ok) {
            socket_->close();
            socket_ = nullptr;
            has_bind_ = false;
            return st;
        }
        return Status::Ok;
    }

    Status accept(Socket*& out) noexcept {
        out = nullptr;
        if (socket_ == nullptr) return Status::Unavailable;
        const Status st = socket_->accept(out);
        if (st == Status::Ok && out == socket_) same_socket_ = true;
        return st;
    }

    /// Пересоздать listener после accepted на том же аппаратном сокете (W5500).
    Status rearm() noexcept {
        if (factory_ == nullptr || port_ == 0u) return Status::Unavailable;
        const uint16_t p = port_;
        uint8_t bind[4]{};
        const bool bound = has_bind_;
        for (uint8_t i = 0u; i < 4u; ++i) bind[i] = bind_addr_[i];
        close();
        return open(*factory_, p, bound ? bind : nullptr);
    }

    void close() noexcept {
        if (socket_ != nullptr) { socket_->close(); socket_ = nullptr; }
        same_socket_ = false;
    }

    bool listening() const noexcept { return socket_ != nullptr; }
    bool same_socket() const noexcept { return same_socket_; }
    uint16_t port() const noexcept { return port_; }

private:
    Factory* factory_ = nullptr;
    Socket* socket_ = nullptr;
    uint16_t port_ = 0u;
    uint8_t bind_addr_[4] = {};
    bool has_bind_ = false;
    bool same_socket_ = false;
};

/// Проверка «host — IPv4-литерал».
inline bool parse_ipv4(const char* text, uint8_t out[4]) noexcept {
    if (text == nullptr) return false;
    uint32_t part = 0u, value = 0u, count = 0u;
    for (const char* p = text;; ++p) {
        const char c = *p;
        if (c >= '0' && c <= '9') {
            value = value * 10u + static_cast<uint32_t>(c - '0');
            if (value > 255u) return false;
            part = 1u;
        } else if (c == '.' || c == '\0') {
            if (part == 0u || count >= 4u) return false;
            out[count++] = static_cast<uint8_t>(value);
            value = 0u;
            part = 0u;
            if (c == '\0') break;
        } else {
            return false;
        }
    }
    return count == 4u;
}

} // namespace embed::net
