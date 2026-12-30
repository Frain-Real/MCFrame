// Общие fuzz-заглушки для libFuzzer-целей сети.
#pragma once

#include "os/net/socket.hpp"

#include <cstdint>

namespace fuzz {

using embed::Size;
using embed::net::Endpoint;
using embed::net::Factory;
using embed::net::Protocol;
using embed::net::Socket;
using embed::Status;

/// Сокет, отдающий фаззерные байты порциями до конца буфера.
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

/// Фабрика, отдающая единственный Tcp-сокет и resolv'ящий любой хост в localhost.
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

} // namespace fuzz
