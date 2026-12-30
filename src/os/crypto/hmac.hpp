// HMAC-SHA256 (RFC 2104 / FIPS 198-1).
#pragma once

#include "crypto_utils.hpp"
#include "sha2.hpp"

#include <cstddef>
#include <cstdint>

namespace embed {
namespace crypto {

constexpr Size HmacSha256BlockSize = 64u;
constexpr Size HmacSha256OutSize   = 32u;

class HmacSha256 {
public:
    /// key может быть nullptr при key_len == 0 (тогда ключ — нули).
    HmacSha256(const void* key, Size key_len) noexcept;

    void update(const void* data, Size len) noexcept;

    void finalize(uint8_t out[HmacSha256OutSize]) noexcept;

private:
    Sha256  inner_;
    uint8_t outer_key_[HmacSha256BlockSize];
};

void hmac_sha256(const void* key, Size key_len,
                 const void* data, Size data_len,
                 uint8_t out[HmacSha256OutSize]) noexcept;

/// Проверка тега за постоянное время.
bool hmac_sha256_verify(const void* key, Size key_len,
                        const void* data, Size data_len,
                        const uint8_t expected[HmacSha256OutSize]) noexcept;

}
}
