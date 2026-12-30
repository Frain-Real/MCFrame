#include "os/net/http.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {

using embed::Size;
using embed::net::Endpoint;
using embed::net::Factory;
using embed::net::Protocol;
using embed::net::Socket;
using embed::Status;

class BufferSocket final : public Socket {
public:
    BufferSocket(const uint8_t* data, Size size) noexcept : data_(data), size_(size) {}

    Status connect(const Endpoint&, uint32_t) noexcept override { return Status::Ok; }
    Status send(const void*, Size len, Size& sent) noexcept override {
        sent = len;
        return Status::Ok;
    }
    Status recv(void* data, Size cap, Size& received, uint32_t) noexcept override {
        received = 0u;
        if (pos_ >= size_) return Status::Unavailable;
        Size n = size_ - pos_;
        if (n > cap) n = cap;
        for (Size i = 0u; i < n; ++i) static_cast<uint8_t*>(data)[i] = data_[pos_ + i];
        pos_ += n;
        received = n;
        return Status::Ok;
    }
    Status send_to(const Endpoint&, const void*, Size, Size& sent) noexcept override {
        sent = 0u;
        return Status::NotSupported;
    }
    Status recv_from(Endpoint&, void*, Size, Size& received, uint32_t) noexcept override {
        received = 0u;
        return Status::NotSupported;
    }
    void close() noexcept override { open_ = false; }
    bool open() const noexcept override { return open_; }

private:
    const uint8_t* data_;
    Size size_;
    Size pos_ = 0u;
    bool open_ = true;
};

class BufferFactory final : public Factory {
public:
    explicit BufferFactory(Socket& socket) noexcept : socket_(&socket) {}

    Status create(Protocol proto, Socket*& out) noexcept override {
        if (proto != Protocol::Tcp) return Status::NotSupported;
        out = socket_;
        return Status::Ok;
    }
    Status resolve(const char*, Endpoint& out) noexcept override {
        out.addr[0] = 127u;
        out.addr[1] = 0u;
        out.addr[2] = 0u;
        out.addr[3] = 1u;
        return Status::Ok;
    }

private:
    Socket* socket_;
};

bool count_body(void* ctx, const uint8_t*, Size len) noexcept {
    *static_cast<Size*>(ctx) += len;
    return true;
}

void run_http(const uint8_t* data, Size size) noexcept {
    BufferSocket socket(data, size);
    BufferFactory factory(socket);
    embed::net::http::Client<256> client;
    embed::net::http::Request req{};
    req.url = "http://example.com/";
    embed::net::http::Response resp{};
    Size body = 0u;
    (void)client.request(factory, req, resp, &count_body, &body, 0u);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (data == nullptr || size > 1024u) return 0;
    const Size n = static_cast<Size>(size);
    run_http(data, n);

    static const char kStatus[] = "HTTP/1.1 200 OK\r\n";
    uint8_t buf[1100]{};
    if (n + sizeof(kStatus) - 1u <= sizeof(buf)) {
        std::memcpy(buf, kStatus, sizeof(kStatus) - 1u);
        std::memcpy(buf + sizeof(kStatus) - 1u, data, n);
        run_http(buf, static_cast<Size>(sizeof(kStatus) - 1u + n));
    }

    static const char kChunked[] =
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n";
    if (n + sizeof(kChunked) - 1u <= sizeof(buf)) {
        std::memcpy(buf, kChunked, sizeof(kChunked) - 1u);
        std::memcpy(buf + sizeof(kChunked) - 1u, data, n);
        run_http(buf, static_cast<Size>(sizeof(kChunked) - 1u + n));
    }
    return 0;
}
