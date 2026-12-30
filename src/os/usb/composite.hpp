#pragma once

#include "usb.hpp"

namespace embed::usb {

/// Склеивает configuration-дескрипторы дочерних классов; endpoint-адреса не должны пересекаться.
template <Size MaxChildren = 3u, Size DescriptorCap = 256u>
class Composite final : public Class {
    static_assert(MaxChildren >= 1u && MaxChildren <= 8u, "Composite: 1..8 children");
    static_assert(DescriptorCap >= 32u, "Composite: descriptor buffer too small");
public:
    Composite(Class* const* children, Size count) noexcept
        : children_(children), count_(count > MaxChildren ? MaxChildren : count) {}

    Status init(Device* dev) noexcept override {
        if (children_ == nullptr || count_ == 0u) return Status::InvalidArg;
        base_[0] = 0u;
        for (Size i = 0u; i < count_; ++i) {
            if (children_[i] == nullptr) return Status::InvalidArg;
            const Status st = children_[i]->init(dev);
            if (st != Status::Ok) return st;
            Size n = 0u;
            const uint8_t* d = children_[i]->config_descriptor(n);
            if (d == nullptr || n < 9u || d[1] != 2u) return Status::InvalidArg;
            base_[i + 1u] = static_cast<uint8_t>(base_[i] + d[4]);
            children_[i]->set_interface_base(base_[i]);
        }
        const Status rs = remap_endpoints();
        if (rs != Status::Ok) return rs;
        return build();
    }

    const uint8_t* config_descriptor(Size& len) const noexcept override {
        len = valid_ ? len_ : 0u;
        return valid_ ? desc_ : nullptr;
    }

    Status control(const Setup& s, const uint8_t* out, Size out_len,
                   const uint8_t*& in, Size& in_len) noexcept override {
        const int child = child_for_interface(static_cast<uint8_t>(s.index));
        if (child < 0) return Status::NotSupported;
        return children_[static_cast<Size>(child)]->control(s, out, out_len, in, in_len);
    }

    void configured() noexcept override {
        for (Size i = 0u; i < count_; ++i) children_[i]->configured();
        configured_ = true;
    }

    void unconfigured() noexcept override {
        for (Size i = 0u; i < count_; ++i) children_[i]->unconfigured();
        configured_ = false;
    }

    void suspended() noexcept override {
        for (Size i = 0u; i < count_; ++i) children_[i]->suspended();
    }
    void resumed() noexcept override {
        for (Size i = 0u; i < count_; ++i) children_[i]->resumed();
    }

    void set_interface(uint16_t iface) noexcept override {
        const int child = child_for_interface(static_cast<uint8_t>(iface));
        if (child >= 0) {
            children_[static_cast<Size>(child)]->set_interface(
                static_cast<uint16_t>(iface - base_[static_cast<Size>(child)]));
        }
    }

    bool is_configured() const noexcept { return configured_; }
    Size descriptor_length() const noexcept { return valid_ ? len_ : 0u; }

private:
    static uint8_t next_ep(uint8_t old, const bool used[256],
                           const bool reserved[256]) noexcept {
        const uint8_t dir = static_cast<uint8_t>(old & 0x80u);
        for (uint8_t n = 1u; n < 16u; ++n) {
            const uint8_t ep = static_cast<uint8_t>(dir | n);
            // Не занимаем адреса, которые встречаются в любом из детей: иначе
            // remap_endpoint(from,to) перепишет и собственный endpoint класса.
            if (!used[ep] && !reserved[ep]) return ep;
        }
        return 0u;
    }

    Status remap_endpoints() noexcept {
        // Сначала резервируем все исходные адреса, чтобы новый адрес не совпал
        // с endpoint'ом, который ещё не обрабатывался.
        bool reserved[256]{};
        for (Size i = 0u; i < count_; ++i) {
            Size n = 0u;
            const uint8_t* d = children_[i]->config_descriptor(n);
            if (d == nullptr || n < 9u) return Status::InvalidArg;
            for (Size pos = 9u; pos + 2u <= n; ) {
                const uint8_t blen = d[pos];
                if (blen < 2u || pos + blen > n) return Status::Corruption;
                if (d[pos + 1u] == 5u && blen >= 7u && d[pos + 2u] != 0u) {
                    reserved[d[pos + 2u]] = true;
                }
                pos += blen;
            }
        }
        bool used[256]{};
        for (Size i = 0u; i < count_; ++i) {
            Size n = 0u;
            const uint8_t* d = children_[i]->config_descriptor(n);
            if (d == nullptr || n < 9u) return Status::InvalidArg;
            for (Size pos = 9u; pos + 2u <= n; ) {
                const uint8_t blen = d[pos];
                const uint8_t type = d[pos + 1u];
                if (blen < 2u || pos + blen > n) return Status::Corruption;
                if (type == 5u && blen >= 7u) {
                    const uint8_t ep = d[pos + 2u];
                    if (ep != 0u && used[ep]) {
                        const uint8_t to = next_ep(ep, used, reserved);
                        if (to == 0u) return Status::NotSupported;
                        const Status st = children_[i]->remap_endpoint(ep, to);
                        if (st != Status::Ok) return Status::NotSupported;
                        used[to] = true;
                    } else if (ep != 0u) {
                        used[ep] = true;
                    }
                }
                pos += blen;
            }
        }
        return Status::Ok;
    }

    int child_for_interface(uint8_t iface) const noexcept {
        for (Size i = 0u; i < count_; ++i) {
            if (iface >= base_[i] && iface < base_[i + 1u]) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    Status build() noexcept {
        desc_[0] = 9u; desc_[1] = 2u;
        desc_[2] = 0u; desc_[3] = 0u;
        desc_[4] = base_[count_];
        desc_[5] = 1u;
        desc_[6] = 0u;
        desc_[7] = 0x80u;
        desc_[8] = 50u;
        Size out = 9u;
        bool endpoints[256]{};
        for (Size i = 0u; i < count_; ++i) {
            Size n = 0u;
            const uint8_t* d = children_[i]->config_descriptor(n);
            if (d == nullptr || n < 9u) return Status::InvalidArg;
            // IAD (8 байт) нужен функции из нескольких интерфейсов (CDC/RNDIS):
            // иначе хост не сгруппирует интерфейсы в одно устройство.
            if (d[4] > 1u) {
                uint8_t fn_class = 0u, fn_sub = 0u, fn_proto = 0u;
                for (Size p = 9u; p + 2u <= n; ) {
                    const uint8_t bl = d[p];
                    if (bl < 2u || p + bl > n) break;
                    if (d[p + 1u] == 4u && bl >= 9u) {
                        fn_class = d[p + 5u];
                        fn_sub = d[p + 6u];
                        fn_proto = d[p + 7u];
                        break;
                    }
                    p += bl;
                }
                if (out + 8u > sizeof(desc_)) return Status::NoMemory;
                desc_[out + 0u] = 8u;
                desc_[out + 1u] = 0x0Bu;
                desc_[out + 2u] = base_[i];
                desc_[out + 3u] = d[4];
                desc_[out + 4u] = fn_class;
                desc_[out + 5u] = fn_sub;
                desc_[out + 6u] = fn_proto;
                desc_[out + 7u] = 0u;
                out += 8u;
            }
            Size pos = 9u;
            while (pos + 2u <= n) {
                const uint8_t blen = d[pos];
                const uint8_t type = d[pos + 1u];
                if (blen < 2u || pos + blen > n) return Status::Corruption;
                if (type == 4u && blen >= 9u) {
                    if (out + blen > sizeof(desc_)) return Status::NoMemory;
                    for (uint8_t k = 0u; k < blen; ++k) desc_[out + k] = d[pos + k];
                    desc_[out + 2u] = static_cast<uint8_t>(base_[i] + d[pos + 2u]);
                } else if (type == 5u && blen >= 7u) {
                    const uint8_t ep = d[pos + 2u];
                    if (ep != 0u && endpoints[ep]) return Status::NotSupported;
                    endpoints[ep] = true;
                    if (out + blen > sizeof(desc_)) return Status::NoMemory;
                    for (uint8_t k = 0u; k < blen; ++k) desc_[out + k] = d[pos + k];
                } else {
                    if (out + blen > sizeof(desc_)) return Status::NoMemory;
                    for (uint8_t k = 0u; k < blen; ++k) desc_[out + k] = d[pos + k];
                }
                out += blen;
                pos += blen;
            }
        }
        len_ = out;
        desc_[2] = static_cast<uint8_t>(len_ & 0xFFu);
        desc_[3] = static_cast<uint8_t>(len_ >> 8);
        valid_ = true;
        return Status::Ok;
    }

    Class* const* children_ = nullptr;
    Size count_ = 0u;
    uint8_t base_[MaxChildren + 1u]{};
    uint8_t desc_[DescriptorCap]{};
    Size len_ = 0u;
    bool valid_ = false;
    bool configured_ = false;
    };

} // namespace embed::usb
