#pragma once

#include "tls.hpp"
#include "../nvs/nvs.hpp"

namespace embed::net {

class CaStore {
public:
    static constexpr Size kMaxCerts = 4u;
    static constexpr Size kMaxCert = 2048u;
    static constexpr Size kBundleCap = kMaxCerts * kMaxCert;

    Status add(uint32_t id, const void* data, Size len) noexcept {
        if (data == nullptr || len == 0u || len > kMaxCert) return Status::InvalidArg;
        if (find(id) != nullptr) return Status::AlreadyExists;
        if (count_ >= kMaxCerts) return Status::NoMemory;
        Cert& c = certs_[count_++];
        c.id = id;
        c.len = static_cast<uint16_t>(len);
        const auto* p = static_cast<const uint8_t*>(data);
        for (Size i = 0u; i < len; ++i) c.data[i] = p[i];
        rebuild();
        return Status::Ok;
    }

    Status remove(uint32_t id) noexcept {
        Cert* c = find(id);
        if (c == nullptr) return Status::NotFound;
        const Size idx = static_cast<Size>(c - certs_);
        for (Size i = idx + 1u; i < count_; ++i) certs_[i - 1u] = certs_[i];
        --count_;
        rebuild();
        return Status::Ok;
    }

    void clear() noexcept { count_ = 0u; bundle_len_ = 0u; }
    Size count() const noexcept { return count_; }
    const uint8_t* bundle() const noexcept { return bundle_; }
    Size bundle_len() const noexcept { return bundle_len_; }

    TlsConfig config(bool verify = true, const char* alpn = nullptr) const noexcept {
        TlsConfig c{};
        c.ca = bundle_len_ != 0u ? bundle_ : nullptr;
        c.ca_len = bundle_len_;
        c.verify = verify;
        c.alpn = alpn;
        return c;
    }

    /// Сохранить bundle в NVS (ключ должен быть <= 15 символов).
    Status save(hal::INvs& nvs, const char* key = "tls_ca") noexcept {
        if (bundle_len_ == 0u) return Status::InvalidArg;
        return nvs.write(key, bundle_, bundle_len_);
    }

    /// Загрузить bundle из NVS; он трактуется как один PEM/DER bundle.
    Status load(hal::INvs& nvs, const char* key = "tls_ca") noexcept {
        Size got = 0u;
        const Status st = nvs.read(key, bundle_, sizeof(bundle_), got);
        if (st != Status::Ok) return st;
        if (got == 0u) return Status::NotFound;
        count_ = 0u;
        Size pos = 0u;
        while (pos < got) {
            const Size n = next_cert_len(bundle_ + pos, got - pos);
            if (n == 0u || n > kMaxCert || count_ >= kMaxCerts) {
                count_ = 0u;
                bundle_len_ = 0u;
                return Status::Corruption;
            }
            Cert& c = certs_[count_];
            c.id = static_cast<uint32_t>(count_);
            c.len = static_cast<uint16_t>(n);
            for (Size i = 0u; i < n; ++i) c.data[i] = bundle_[pos + i];
            ++count_;
            pos += n;
        }
        rebuild();
        return Status::Ok;
    }

private:
    struct Cert {
        uint32_t id = 0u;
        uint16_t len = 0u;
        uint8_t data[kMaxCert]{};
    };
    static bool starts_with(const uint8_t* p, Size len, const char* s) noexcept {
        Size i = 0u;
        while (s[i] != '\0') {
            if (i >= len || p[i] != static_cast<uint8_t>(s[i])) return false;
            ++i;
        }
        return true;
    }
    static Size pem_block_len(const uint8_t* p, Size len) noexcept {
        if (!starts_with(p, len, "-----BEGIN ")) return 0u;
        Size end_pos = len;
        for (Size i = 11u; i + 9u <= len; ++i) {
            if (starts_with(p + i, len - i, "-----END ")) {
                end_pos = i;
                break;
            }
        }
        if (end_pos == len) return 0u;
        Size q = end_pos + 9u; // после "-----END "
        while (q + 5u <= len && !starts_with(p + q, len - q, "-----")) ++q;
        if (q + 5u > len) return 0u;
        Size end = q + 5u;
        if (end < len && p[end] == '\r') ++end;
        if (end < len && p[end] == '\n') ++end;
        return end;
    }
    static Size der_block_len(const uint8_t* p, Size len) noexcept {
        if (len < 2u || p[0] != 0x30u) return 0u;
        const uint8_t b = p[1];
        Size header = 2u;
        Size body = 0u;
        if ((b & 0x80u) == 0u) {
            body = b;
        } else {
            const Size bytes = static_cast<Size>(b & 0x7Fu);
            if (bytes == 0u || bytes > 4u || 2u + bytes > len) return 0u;
            for (Size i = 0u; i < bytes; ++i) {
                if (body > (static_cast<Size>(-1) >> 8)) return 0u;
                body = (body << 8) | p[2u + i];
            }
            header = 2u + bytes;
        }
        if (body > len - header) return 0u;
        const Size total = header + body;
        return total <= len ? total : 0u;
    }
    static Size next_cert_len(const uint8_t* p, Size len) noexcept {
        const Size pem = pem_block_len(p, len);
        if (pem != 0u) return pem;
        const Size der = der_block_len(p, len);
        if (der != 0u) return der;
        // Неразобранный одиночный blob (например, нестандартный сертификат)
        // принимаем целиком, если он помещается в один слот.
        return len <= kMaxCert ? len : 0u;
    }
    Cert* find(uint32_t id) noexcept {
        for (Size i = 0u; i < count_; ++i) if (certs_[i].id == id) return &certs_[i];
        return nullptr;
    }
    void rebuild() noexcept {
        bundle_len_ = 0u;
        for (Size i = 0u; i < count_; ++i) {
            for (Size k = 0u; k < certs_[i].len; ++k) {
                bundle_[bundle_len_++] = certs_[i].data[k];
            }
        }
    }

    Cert certs_[kMaxCerts]{};
    Size count_ = 0u;
    uint8_t bundle_[kBundleCap]{};
    Size bundle_len_ = 0u;
};

} // namespace embed::net
