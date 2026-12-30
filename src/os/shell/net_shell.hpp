// Shell поверх TCP-сокета и TCP-сервер с аутентификацией. TcpServer — явный
// opt-in: без адреса, токена и таймаута сессия не откроется.
#pragma once

#include "shell.hpp"
#include "../net/socket.hpp"
#include "../config/time_config.hpp"

namespace embed::shell {

/// Только для сокета, прошедшего аутентификацию (или локального). Опасные
/// команды запрещены, пока не передан allow_dangerous = true.
class TcpConsole {
public:
    TcpConsole() noexcept = default;

    void attach(net::Socket& sock, Console& console,
                bool allow_dangerous = false) noexcept {
        if (console_ != nullptr) detach();
        sock_ = &sock;
        console_ = &console;
        prev_write_ = console.writer();
        prev_ctx_ = console.writer_ctx();
        prev_restricted_ = console.restricted();
        if (console.command_count() == 0u) {
            console.init(&TcpConsole::writer, this);
        } else {
            console.bind_writer(&TcpConsole::writer, this);
        }
        console.set_restricted(!allow_dangerous);
        console.reset_input();
        console.clear_history();
        closed_ = false;
    }

    void detach() noexcept {
        if (console_ != nullptr) {
            console_->bind_writer(prev_write_, prev_ctx_);
            console_->set_restricted(prev_restricted_);
            console_->prompt();
        }
        sock_ = nullptr;
        console_ = nullptr;
        closed_ = false;
    }

    /// Забрать доступные байты без блокировки; false — соединение закрыто.
    bool poll() noexcept {
        if (sock_ == nullptr || console_ == nullptr) return false;
        uint8_t buf[32]{};
        // Ограничиваем число чтений за вызов, чтобы poll() не мог крутиться
        // бесконечно на потоке данных.
        for (Size reads = 0u; reads < kMaxReadsPerPoll; ++reads) {
            Size got = 0u;
            const Status st = sock_->recv(buf, sizeof(buf), got, 10u);
            if (st == Status::Ok) {
                if (got == 0u) { closed_ = true; break; }
                for (Size i = 0u; i < got; ++i) console_->feed(static_cast<char>(buf[i]));
            } else if (st == Status::Timeout || st == Status::Busy) {
                break;
            } else {
                closed_ = true;
                break;
            }
        }
        return !closed_;
    }

    bool attached() const noexcept { return sock_ != nullptr; }
    Console& console() noexcept { return *console_; }

private:
    static constexpr Size kMaxReadsPerPoll = 8u;

    static bool send_all(net::Socket& sock, const char* text, Size n) noexcept {
        Size off = 0u;
        while (off < n) {
            Size sent = 0u;
            const Status st = sock.send(text + off, n - off, sent);
            if (st != Status::Ok || sent == 0u) return false;
            off += sent;
        }
        return true;
    }

    static void writer(void* ctx, const char* text) noexcept {
        auto* self = static_cast<TcpConsole*>(ctx);
        if (self == nullptr || self->sock_ == nullptr || text == nullptr) return;
        Size n = 0u;
        while (text[n] != '\0') ++n;
        (void)send_all(*self->sock_, text, n);
    }

    net::Socket* sock_ = nullptr;
    Console* console_ = nullptr;
    Writer prev_write_ = nullptr;
    void* prev_ctx_ = nullptr;
    bool prev_restricted_ = false;
    bool closed_ = false;
};

/// Один слушающий сокет + одно активное соединение. Токен обязателен,
/// слушатель привязан к явному адресу, опасные команды запрещены.
/// Без работающего OsTimer таймаут не отсчитать — begin() откажет.
class TcpServer {
public:
    enum class State : uint8_t { Closed, Listening, Authenticating, Shell };

    static constexpr Size kTokenMin = 8u;
    static constexpr Size kTokenMax = 64u;

    struct Config {
        uint16_t port = 0u;
        const char* token = nullptr;

        /// Сколько ждать ввода токена (и каждого повтора после ошибки).
        uint32_t auth_timeout_ms = 30000u;
        /// Сколько ждать активности в открытой shell-сессии; 0 запрещён.
        uint32_t idle_timeout_ms = 300000u;
        /// Сколько неудачных попыток до разрыва соединения (1..10).
        uint8_t max_auth_attempts = 3u;

        /// Разрешить команды с kCommandDangerous в этой сессии.
        bool allow_dangerous = false;

        /// Обязательна: без привязки begin() вернёт InvalidArg.
        bool bind_interface = false;
        uint8_t bind_addr[4] = {0, 0, 0, 0};

        /// Дополнительный фильтр клиентов по подсети (например, AP 192.168.4.0/24).
        bool allow_peers = false;
        uint8_t allow_addr[4] = {0, 0, 0, 0};
        uint8_t allow_mask[4] = {0, 0, 0, 0};
    };

    TcpServer(net::Factory& factory, Console& console) noexcept
        : factory_(&factory), console_(&console) {}

    Status begin(const Config& cfg) noexcept {
        if (listener_.listening()) return Status::AlreadyExists;
        if (cfg.port == 0u) return Status::InvalidArg;
        if (cfg.auth_timeout_ms == 0u) return Status::InvalidArg;
        if (cfg.idle_timeout_ms == 0u) return Status::InvalidArg;
        if (cfg.max_auth_attempts == 0u || cfg.max_auth_attempts > 10u) {
            return Status::InvalidArg;
        }
        if (cfg.token == nullptr) return Status::InvalidArg;

        Size token_len = 0u;
        while (token_len <= kTokenMax && cfg.token[token_len] != '\0') {
            const uint8_t c = static_cast<uint8_t>(cfg.token[token_len]);
            if (c <= 0x20u || c >= 0x7Fu) return Status::InvalidArg;
            ++token_len;
        }
        if (token_len < kTokenMin || token_len > kTokenMax) return Status::InvalidArg;

        // Слушать все интерфейсы нельзя: консоль должна быть привязана к адресу.
        if (!cfg.bind_interface || all_zero(cfg.bind_addr)) return Status::InvalidArg;

        const bool peers = cfg.allow_peers;
        if (peers && all_zero(cfg.allow_mask)) return Status::InvalidArg;

        // Без тика таймаут аутентификации не сработает.
        if (!config::OsTimer::TimeAvailable()) return Status::Unavailable;

        const Status st = listener_.open(*factory_, cfg.port, cfg.bind_addr);
        if (st != Status::Ok) {
            state_ = State::Closed;
            return st;
        }

        for (Size i = 0u; i <= kTokenMax; ++i) token_[i] = '\0';
        for (Size i = 0u; i < token_len; ++i) token_[i] = cfg.token[i];
        token_len_ = token_len;
        auth_timeout_ms_ = cfg.auth_timeout_ms;
        idle_timeout_ms_ = cfg.idle_timeout_ms;
        max_auth_attempts_ = cfg.max_auth_attempts;
        allow_dangerous_ = cfg.allow_dangerous;
        allow_peers_ = peers;
        if (peers) {
            for (Size i = 0u; i < 4u; ++i) {
                allow_addr_[i] = cfg.allow_addr[i];
                allow_mask_[i] = cfg.allow_mask[i];
            }
        } else {
            for (Size i = 0u; i < 4u; ++i) {
                allow_addr_[i] = 0u;
                allow_mask_[i] = 0u;
            }
        }
        client_ = nullptr;
        reset_auth();
        state_ = State::Listening;
        return Status::Ok;
    }

    void poll() noexcept {
        if (!listener_.listening()) return;
        if (client_ == nullptr) {
            net::Socket* accepted = nullptr;
            const Status st = listener_.accept(accepted);
            if (st == Status::Ok && accepted != nullptr) {
                client_ = accepted;
                reset_auth();
                auth_attempts_ = 0u;
                auth_start_ms_ = config::OsTimer::TimeAvailable()
                    ? config::OsTimer::NowMs() : 0u;
                state_ = State::Authenticating;

                if (allow_peers_) {
                    net::Endpoint peer{};
                    const Status ps = accepted->peer(peer);
                    if (ps != Status::Ok || !peer_allowed(peer.addr)) {
                        send_text("access denied\r\n");
                        end_client();
                        return;
                    }
                }
                send_text("MCFrame shell: authentication required\r\nToken: ");
            }
            return;
        }

        for (Size reads = 0u; reads < kMaxReadsPerPoll; ++reads) {
            if (state_ == State::Authenticating && auth_timed_out()) {
                send_text("authentication timeout\r\n");
                end_client();
                return;
            }
            if (state_ == State::Shell && shell_idle_timed_out()) {
                send_text("session idle timeout\r\n");
                end_client();
                return;
            }
            uint8_t buf[32]{};
            Size got = 0u;
            const Status st = client_->recv(buf, sizeof(buf), got, 10u);
            if (st == Status::Ok) {
                if (got == 0u) { end_client(); return; }
                if (state_ == State::Shell) {
                    last_rx_ms_ = config::OsTimer::TimeAvailable()
                        ? config::OsTimer::NowMs() : 0u;
                }
                for (Size i = 0u; i < got; ++i) {
                    const char c = static_cast<char>(buf[i]);
                    if (state_ == State::Authenticating) {
                        if (!auth_byte(c)) return;
                    } else if (state_ == State::Shell) {
                        session_console_.feed(c);
                    }
                }
            } else if (st == Status::Timeout || st == Status::Busy) {
                break;
            } else {
                end_client();
                return;
            }
        }
        if (client_ != nullptr && !client_->open()) end_client();
    }

    void end_client() noexcept {
        client_console_.detach();
        const bool same = listener_.same_socket();
        if (client_ != nullptr) client_->close();
        client_ = nullptr;
        reset_auth();
        auth_attempts_ = 0u;
        if (same) (void)listener_.rearm();
        state_ = listener_.listening() ? State::Listening : State::Closed;
    }

    bool listening() const noexcept { return listener_.listening(); }
    bool connected() const noexcept { return client_ != nullptr; }
    State state() const noexcept { return state_; }
    bool authenticated() const noexcept { return state_ == State::Shell; }

private:
    static constexpr Size kMaxReadsPerPoll = 8u;

    static bool all_zero(const uint8_t a[4]) noexcept {
        return a[0] == 0u && a[1] == 0u && a[2] == 0u && a[3] == 0u;
    }

    void reset_auth() noexcept {
        auth_len_ = 0u;
        auth_overflow_ = false;
        auth_swallow_lf_ = false;
        auth_start_ms_ = 0u;
        for (Size i = 0u; i <= kTokenMax; ++i) auth_input_[i] = '\0';
    }

    void send_text(const char* text) noexcept {
        if (client_ == nullptr || text == nullptr) return;
        Size n = 0u;
        while (text[n] != '\0') ++n;
        Size off = 0u;
        while (off < n) {
            Size sent = 0u;
            const Status st = client_->send(text + off, n - off, sent);
            if (st != Status::Ok || sent == 0u) break;
            off += sent;
        }
    }

    bool peer_allowed(const uint8_t addr[4]) const noexcept {
        for (Size i = 0u; i < 4u; ++i) {
            if ((addr[i] & allow_mask_[i]) != (allow_addr_[i] & allow_mask_[i])) {
                return false;
            }
        }
        return true;
    }

    bool auth_timed_out() const noexcept {
        if (!config::OsTimer::TimeAvailable()) return true;
        return config::OsTimer::NowMs() - auth_start_ms_ >= auth_timeout_ms_;
    }

    bool shell_idle_timed_out() const noexcept {
        if (!config::OsTimer::TimeAvailable()) return true;
        return config::OsTimer::NowMs() - last_rx_ms_ >= idle_timeout_ms_;
    }

    bool token_equal() const noexcept {
        uint8_t diff = (auth_len_ == token_len_) ? 0u : 1u;
        for (Size i = 0u; i < kTokenMax; ++i) {
            const uint8_t a = (i < auth_len_)
                ? static_cast<uint8_t>(auth_input_[i]) : 0u;
            const uint8_t b = (i < token_len_)
                ? static_cast<uint8_t>(token_[i]) : 0u;
            diff |= static_cast<uint8_t>(a ^ b);
        }
        return diff == 0u;
    }

    bool auth_submit() noexcept {
        auth_input_[auth_len_] = '\0';
        const bool ok = !auth_overflow_ && token_equal();
        auth_len_ = 0u;
        auth_overflow_ = false;
        if (ok) {
            auth_attempts_ = 0u;
            (void)session_console_.copy_commands(*console_);
            client_console_.attach(*client_, session_console_, allow_dangerous_);
            state_ = State::Shell;
            last_rx_ms_ = config::OsTimer::TimeAvailable()
                ? config::OsTimer::NowMs() : 0u;
            send_text("OK\r\n");
            session_console_.prompt();
            return true;
        }

        ++auth_attempts_;
        if (auth_attempts_ >= max_auth_attempts_) {
            send_text("authentication failed: too many attempts\r\n");
            end_client();
            return false;
        }
        auth_start_ms_ = config::OsTimer::TimeAvailable()
            ? config::OsTimer::NowMs() : 0u;
        send_text("authentication failed\r\nToken: ");
        return true;
    }

    bool auth_byte(char c) noexcept {
        if (auth_swallow_lf_) {
            auth_swallow_lf_ = false;
            if (c == '\n') return true;
        }
        if (c == '\r' || c == '\n') {
            if (c == '\r') auth_swallow_lf_ = true;
            return auth_submit();
        }
        if (c == '\b' || c == 127) {
            if (auth_len_ > 0u) {
                --auth_len_;
                auth_overflow_ = false;
            }
            return true;
        }
        if (c < 32 || c >= 127) return true;
        if (auth_overflow_) return true;
        if (auth_len_ >= kTokenMax) {
            auth_overflow_ = true;
            return true;
        }
        auth_input_[auth_len_++] = c;
        return true;
    }

    net::Factory* factory_ = nullptr;
    Console* console_ = nullptr;
    net::Listener listener_{};
    net::Socket* client_ = nullptr;
    TcpConsole client_console_{};
    Console session_console_{};
    State state_ = State::Closed;

    char token_[kTokenMax + 1] = {};
    Size token_len_ = 0u;
    char auth_input_[kTokenMax + 1] = {};
    Size auth_len_ = 0u;
    bool auth_overflow_ = false;
    bool auth_swallow_lf_ = false;
    uint8_t auth_attempts_ = 0u;
    uint8_t max_auth_attempts_ = 3u;
    uint32_t auth_timeout_ms_ = 30000u;
    uint32_t idle_timeout_ms_ = 300000u;
    uint64_t auth_start_ms_ = 0u;
    uint64_t last_rx_ms_ = 0u;
    bool allow_dangerous_ = false;
    bool allow_peers_ = false;
    uint8_t allow_addr_[4] = {0, 0, 0, 0};
    uint8_t allow_mask_[4] = {0, 0, 0, 0};
};

} // namespace embed::shell
