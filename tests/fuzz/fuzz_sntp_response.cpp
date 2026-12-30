#include "os/net/sntp.hpp"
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

class ScriptedUdpSocket final : public Socket {
public:
    ScriptedUdpSocket(const uint8_t* data, Size size) noexcept : data_(data), size_(size) {}

    Status connect(const Endpoint&, uint32_t) noexcept override { return Status::NotSupported; }
    Status send(const void*, Size, Size& sent) noexcept override {
        sent = 0u;
        return Status::NotSupported;
    }
    Status recv(void*, Size, Size& received, uint32_t) noexcept override {
        received = 0u;
        return Status::NotSupported;
    }
    Status send_to(const Endpoint&, const void* data, Size len, Size& sent) noexcept override {
        sent = 0u;
        if (data == nullptr || len > sizeof(req_)) return Status::InvalidArg;
        for (Size i = 0u; i < len; ++i) req_[i] = static_cast<const uint8_t*>(data)[i];
        req_len_ = len;
        sent = len;
        return Status::Ok;
    }
    Status recv_from(Endpoint& from, void* data, Size cap, Size& received,
                     uint32_t) noexcept override {
        received = 0u;
        if (responded_ || data == nullptr) return Status::Unavailable;
        responded_ = true;
        Size n = size_ < 48u ? size_ : 48u;
        if (n > cap) n = cap;
        for (Size i = 0u; i < n; ++i) static_cast<uint8_t*>(data)[i] = data_[i];
        if (n == 48u && req_len_ == 48u) {
            for (uint8_t i = 0u; i < 8u; ++i) {
                static_cast<uint8_t*>(data)[24u + i] = req_[40u + i];
            }
        }
        from.addr[0] = 127u;
        from.addr[1] = 0u;
        from.addr[2] = 0u;
        from.addr[3] = 1u;
        from.port = 123u;
        received = n;
        return Status::Ok;
    }
    void close() noexcept override { open_ = false; }
    bool open() const noexcept override { return open_; }

private:
    const uint8_t* data_;
    Size size_;
    bool responded_ = false;
    uint8_t req_[48]{};
    Size req_len_ = 0u;
    bool open_ = true;
};

class BufferFactory final : public Factory {
public:
    explicit BufferFactory(Socket& socket) noexcept : socket_(&socket) {}

    Status create(Protocol proto, Socket*& out) noexcept override {
        if (proto != Protocol::Udp) return Status::NotSupported;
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

void run_sntp(const uint8_t* data, Size size) noexcept {
    ScriptedUdpSocket socket(data, size);
    BufferFactory factory(socket);
    embed::net::sntp::Result result{};
    (void)embed::net::sntp::query(factory, "127.0.0.1", 0u, result);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (data == nullptr || size > 1024u) return 0;
    const Size n = static_cast<Size>(size);
    run_sntp(data, n);

    uint8_t src[8]{};
    const Size src_len = n < sizeof(src) ? n : static_cast<Size>(sizeof(src));
    if (src_len > 0u) std::memcpy(src, data, src_len);
    uint8_t norm[48]{};
    const Size copy = n < sizeof(norm) ? n : static_cast<Size>(sizeof(norm));
    if (copy > 0u) std::memcpy(norm, data, copy);
    norm[0] = static_cast<uint8_t>(
        ((src[0] % 3u) << 6u) |
        ((3u + ((src[0] >> 2u) & 1u)) << 3u) |
        4u);
    norm[1] = static_cast<uint8_t>(1u + (src[1] % 15u));
    norm[2] = static_cast<uint8_t>(4u + (src[2] % 14u));
    norm[3] = static_cast<uint8_t>(
        static_cast<int8_t>(-static_cast<int>(src[3] % 31u)));
    norm[4] = 0u;
    norm[5] = 0u;
    norm[6] = 0u;
    norm[7] = 0u;
    norm[8] = 0u;
    norm[9] = 0u;
    norm[10] = static_cast<uint8_t>(src[4] & 1u);
    norm[11] = src[5];
    const uint32_t secs = 2208988800u + (static_cast<uint32_t>(src[6]) << 8u) + src[7];
    norm[40] = static_cast<uint8_t>(secs >> 24u);
    norm[41] = static_cast<uint8_t>(secs >> 16u);
    norm[42] = static_cast<uint8_t>(secs >> 8u);
    norm[43] = static_cast<uint8_t>(secs);
    run_sntp(norm, sizeof(norm));
    return 0;
}
