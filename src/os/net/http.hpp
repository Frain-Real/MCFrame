#pragma once

#include "socket.hpp"

namespace embed::net::http {

struct Url {
    char     host[96]{};
    uint16_t port = 80u;
    char     path[160] = "/";
    bool     tls = false;
};

/// Разобрать http://host[:port][/path]. false — URL некорректен.
bool parse_url(const char* url, Url& out) noexcept;

struct Response {
    int      status = 0;
    uint64_t content_length = 0u;
    char     content_type[64]{};
    bool     chunked = false;
    bool     has_content_length = false;
};

/// Получатель тела. Возвращает false — приём прервать (ошибка/переполнение).
using BodySink = bool (*)(void* ctx, const uint8_t* data, Size len) noexcept;

struct Request {
    const char* method  = "GET";
    const char* url     = nullptr;
    const char* headers = nullptr;   ///< дополнительные "Name: value\r\n"
    const void* body    = nullptr;
    Size        body_len = 0u;
};

template <Size Capacity = 512u>
class Client {
private:
    struct Deadline {
        uint32_t total_ms = 0u;
        uint64_t end_ms = 0u;
        bool     timed = false;

        void start(uint32_t timeout_ms) noexcept {
            total_ms = timeout_ms;
            timed = timeout_ms != 0u && config::OsTimer::TimeAvailable();
            end_ms = timed ? config::OsTimer::NowMs() + timeout_ms : 0u;
        }
        bool expired() const noexcept {
            return timed && config::OsTimer::NowMs() >= end_ms;
        }
        uint32_t remaining() const noexcept {
            if (!timed) return total_ms;
            const uint64_t now = config::OsTimer::NowMs();
            if (now >= end_ms) return 0u;
            const uint64_t left = end_ms - now;
            return left > 0xFFFFFFFFull ? 0xFFFFFFFFu
                                        : static_cast<uint32_t>(left);
        }
    };

public:
    Client() noexcept = default;

    /// HTTPS включать явно: по умолчанию отклоняется, чтобы не отправить запрос открыто на 443.
    void enable_tls(bool on = true) noexcept { tls_enabled_ = on; }

    Status request(Factory& factory, const Request& req, Response& resp,
                   BodySink sink = nullptr, void* sink_ctx = nullptr,
                   uint32_t timeout_ms = 5000u) noexcept {
        if (req.url == nullptr) return Status::InvalidArg;
        resp = Response{};
        Url url{};
        if (!parse_url(req.url, url)) return Status::InvalidArg;
        if (url.tls && !tls_enabled_) return Status::NotSupported;
        if (req.body_len > 0u && req.body == nullptr) return Status::InvalidArg;
        deadline_.start(timeout_ms);

        Socket* s = nullptr;
        Status st = factory.create(Protocol::Tcp, s);
        if (st != Status::Ok || s == nullptr) return (st == Status::Ok) ? Status::NoMemory : st;

        Endpoint ep{};
        ep.port = url.port;
        st = factory.resolve(url.host, ep);
        if (st != Status::Ok) { s->close(); return st; }
        st = s->connect(ep, deadline_.remaining());
        if (st != Status::Ok) { s->close(); return st; }
        if (deadline_.expired()) { s->close(); return Status::Timeout; }
        sock_ = s;

        st = send_str(req.method);
        if (st == Status::Ok) st = send_str(" ");
        if (st == Status::Ok) st = send_str(url.path);
        if (st == Status::Ok) st = send_str(" HTTP/1.1\r\nHost: ");
        if (st == Status::Ok) st = send_str(url.host);
        if (st == Status::Ok &&
            ((url.tls && url.port != 443u) || (!url.tls && url.port != 80u))) {
            st = send_str(":");
            if (st == Status::Ok) st = send_u32(url.port);
        }
        if (st == Status::Ok) st = send_str("\r\nConnection: close\r\n");
        if (st == Status::Ok && req.body_len > 0u) {
            st = send_str("Content-Length: ");
            if (st == Status::Ok) st = send_u32(static_cast<uint32_t>(req.body_len));
            if (st == Status::Ok) st = send_str("\r\n");
        }
        if (st == Status::Ok && req.headers != nullptr) st = send_str(req.headers);
        if (st == Status::Ok) st = send_str("\r\n");
        if (st == Status::Ok && req.body_len > 0u) {
            st = send_all(req.body, req.body_len);
        }
        if (st != Status::Ok) { s->close(); sock_ = nullptr; return st; }

        st = read_headers(resp);
        if (st != Status::Ok) { s->close(); sock_ = nullptr; return st; }

        if (resp.status == 204 || resp.status == 304) st = Status::Ok;
        else if (resp.chunked) st = read_chunked(sink, sink_ctx);
        else if (resp.has_content_length) st = read_exact_body(resp.content_length, sink, sink_ctx);
        else st = read_until_close(sink, sink_ctx);

        s->close();
        sock_ = nullptr;
        return st;
    }

    Status get(Factory& factory, const char* url, Response& resp,
               BodySink sink = nullptr, void* ctx = nullptr,
               uint32_t timeout_ms = 5000u) noexcept {
        Request r{};
        r.url = url;
        return request(factory, r, resp, sink, ctx, timeout_ms);
    }

    Status post(Factory& factory, const char* url, const void* body, Size len,
                Response& resp, BodySink sink = nullptr, void* ctx = nullptr,
                uint32_t timeout_ms = 5000u) noexcept {
        Request r{};
        r.method = "POST";
        r.url = url;
        r.body = body;
        r.body_len = len;
        r.headers = "Content-Type: application/octet-stream\r\n";
        return request(factory, r, resp, sink, ctx, timeout_ms);
    }

private:
    Status send_str(const char* s) noexcept {
        if (s == nullptr) return Status::InvalidArg;
        Size n = 0u;
        while (s[n] != '\0') ++n;
        return send_all(s, n);
    }
    Status send_u32(uint32_t v) noexcept {
        char b[11]{};
        uint8_t i = 0u;
        do { b[i++] = static_cast<char>('0' + (v % 10u)); v /= 10u; } while (v != 0u);
        char out[11]{};
        for (uint8_t k = 0u; k < i; ++k) out[k] = b[i - 1u - k];
        return send_all(out, i);
    }
    Status send_all(const void* p, Size n) noexcept {
        const auto* b = static_cast<const uint8_t*>(p);
        Size done = 0u;
        while (done < n) {
            if (deadline_.expired()) return Status::Timeout;
            Size sent = 0u;
            const Status st = sock_->send(b + done, n - done, sent);
            if (st == Status::Ok) {
                if (sent == 0u) return Status::Aborted;
                if (sent > n - done) return Status::Corruption;
                done += sent;
                continue;
            }
            if (st == Status::Busy) {
                // Busy — не ошибка: повторяем с того же места до дедлайна.
                // При исчерпании deadline_.expired() вернёт Timeout, request()
                // закроет соединение, и обрезанный пакет не останется в потоке.
                continue;
            }
            return st;
        }
        return Status::Ok;
    }

    bool tls_enabled_ = false;
    Deadline deadline_{};

    Status recv_some(void* p, Size cap, Size& got) noexcept {
        got = 0u;
        if (deadline_.expired()) return Status::Timeout;
        const Status st = sock_->recv(p, cap, got, deadline_.remaining());
        if (st == Status::Ok && deadline_.expired()) {
            got = 0u;
            return Status::Timeout;
        }
        return st;
    }

    Status read_line(char* out, Size cap) noexcept {
        Size n = 0u;
        while (n + 1u < cap) {
            uint8_t c = 0u;
            Size got = 0u;
            Status st = recv_some(&c, 1u, got);
            if (st != Status::Ok) return st;
            if (got == 0u) return Status::Unavailable;
            if (c == '\n') {
                if (n > 0u && out[n - 1u] == '\r') --n;
                out[n] = '\0';
                return Status::Ok;
            }
            out[n++] = static_cast<char>(c);
        }
        out[cap - 1u] = '\0';
        return Status::NoMemory;
    }

    static bool starts_with(const char* s, const char* p) noexcept {
        while (*p != '\0') { if (*s++ != *p++) return false; }
        return true;
    }
    static bool starts_with_ci(const char* s, const char* p) noexcept {
        while (*p != '\0') {
            char a = *s++;
            char b = *p++;
            if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
            if (a != b) return false;
        }
        return true;
    }
    static bool parse_u64(const char* s, uint64_t& out) noexcept {
        uint64_t v = 0u;
        if (*s < '0' || *s > '9') return false;
        while (*s >= '0' && *s <= '9') {
            const uint64_t d = static_cast<uint64_t>(*s++ - '0');
            if (v > (UINT64_MAX - d) / 10u) return false;
            v = v * 10u + d;
        }
        while (*s == ' ' || *s == '\t') ++s;
        if (*s != '\0') return false;
        out = v;
        return true;
    }

    Status read_headers(Response& resp) noexcept {
        static constexpr Size kMaxHeaders = 32u;
        static constexpr Size kMaxHeaderBytes = 4096u;
        static constexpr uint8_t kMaxInterim = 8u;
        char line[192]{};
        for (uint8_t interim = 0u; ; ) {
            Status st = read_line(line, sizeof(line));
            if (st != Status::Ok) return st;
            if (!starts_with(line, "HTTP/")) return Status::Corruption;
            resp = Response{};
            const char* p = line;
            while (*p != '\0' && *p != ' ') ++p;
            while (*p == ' ') ++p;
            resp.status = 0;
            uint8_t digits = 0u;
            while (*p >= '0' && *p <= '9' && digits < 3u) {
                resp.status = resp.status * 10 + (*p++ - '0');
                ++digits;
            }
            if (*p >= '0' && *p <= '9') return Status::Corruption;
            if (resp.status < 100 || resp.status > 599) return Status::Corruption;

            Size header_count = 0u;
            Size header_bytes = 0u;
            for (;;) {
                st = read_line(line, sizeof(line));
                if (st != Status::Ok) return st;
                if (line[0] == '\0') break;
                if (++header_count > kMaxHeaders) return Status::NoMemory;
                Size line_len = 0u;
                while (line[line_len] != '\0') ++line_len;
                header_bytes += line_len;
                if (header_bytes > kMaxHeaderBytes) return Status::NoMemory;
                if (starts_with_ci(line, "Content-Length:")) {
                    if (resp.has_content_length) return Status::Corruption;
                    const char* q = line + 15;
                    while (*q == ' ' || *q == '\t') ++q;
                    if (!parse_u64(q, resp.content_length)) return Status::Corruption;
                    resp.has_content_length = true;
                } else if (starts_with_ci(line, "Transfer-Encoding:")) {
                    const char* q = line + 18;
                    while (*q == ' ' || *q == '\t') ++q;
                    if (starts_with_ci(q, "chunked")) resp.chunked = true;
                } else if (starts_with_ci(line, "Content-Type:")) {
                    const char* q = line + 13;
                    while (*q == ' ' || *q == '\t') ++q;
                    Size i = 0u;
                    while (*q != '\0' && i + 1u < sizeof(resp.content_type)) {
                        resp.content_type[i++] = *q++;
                    }
                    resp.content_type[i] = '\0';
                }
            }
            if (resp.status >= 100 && resp.status < 200) {
                // 1xx — промежуточный ответ; заголовки к нему не относятся к финальному.
                if (interim >= kMaxInterim) return Status::Corruption;
                ++interim;
                continue;
            }
            return Status::Ok;
        }
    }

    Status read_exact_body(uint64_t len, BodySink sink, void* ctx) noexcept {
        uint8_t buf[Capacity]{};
        while (len > 0u) {
            const Size want = (len > sizeof(buf)) ? sizeof(buf) : static_cast<Size>(len);
            Size got = 0u;
            const Status st = recv_some(buf, want, got);
            if (st != Status::Ok) return st;
            if (got == 0u) return Status::Unavailable;
            if (sink != nullptr && !sink(ctx, buf, got)) return Status::Aborted;
            len -= got;
        }
        return Status::Ok;
    }

    Status read_chunked(BodySink sink, void* ctx) noexcept {
        char line[64]{};
        for (;;) {
            Status st = read_line(line, sizeof(line));
            if (st != Status::Ok) return st;
            uint64_t n = 0u;
            const char* p = line;
            bool any = false;
            while (true) {
                uint8_t d = 0u;
                if (*p >= '0' && *p <= '9') d = static_cast<uint8_t>(*p - '0');
                else if (*p >= 'a' && *p <= 'f') d = static_cast<uint8_t>(*p - 'a' + 10);
                else if (*p >= 'A' && *p <= 'F') d = static_cast<uint8_t>(*p - 'A' + 10);
                else break;
                if (n > (UINT64_MAX - d) / 16u) return Status::Corruption;
                n = n * 16u + d;
                any = true;
                ++p;
            }
            if (!any) return Status::Corruption;
            while (*p == ' ' || *p == '\t') ++p;
            if (*p != '\0' && *p != ';') return Status::Corruption;
            if (n == 0u) return Status::Ok;
            st = read_exact_body(n, sink, ctx);
            if (st != Status::Ok) return st;
            (void)read_line(line, sizeof(line));
        }
    }

    Status read_until_close(BodySink sink, void* ctx) noexcept {
        uint8_t buf[Capacity]{};
        for (;;) {
            Size got = 0u;
            const Status st = recv_some(buf, sizeof(buf), got);
            // Unavailable и Ok с got==0 — штатный EOF; Timeout — неполное тело.
            if (st == Status::Unavailable) return Status::Ok;
            if (st != Status::Ok) return st;
            if (got == 0u) return Status::Ok;
            if (sink != nullptr && !sink(ctx, buf, got)) return Status::Aborted;
        }
    }

    Socket* sock_ = nullptr;
};

} // namespace embed::net::http
