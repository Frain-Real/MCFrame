// Шифрование значений NVS: AES-128-CTR + HMAC-SHA256 (encrypt-then-MAC).
// CTR без padding (значение может быть не кратно 16); HMAC аутентифицирует, тег усечён до 16 байт.
// Ключ НЕ хранится в NVS: приложение передаёт 32 байта (16 AES + 16 HMAC); nonce уникален для записи,
// AAD — полный ключ (namespace/key), значение нельзя переложить под другое имя.
#pragma once

#include "nvs.hpp"

namespace embed::nvs {

class AesCtrHmac final : public Cipher {
public:
    static constexpr Size KeySize = 32u;
    static constexpr Size TagSize = 16u;

    explicit AesCtrHmac(const uint8_t key[KeySize]) noexcept;
    ~AesCtrHmac() noexcept override;

    AesCtrHmac(const AesCtrHmac&) = delete;
    AesCtrHmac& operator=(const AesCtrHmac&) = delete;

    Size overhead() const noexcept override { return TagSize; }

    Status seal(uint64_t nonce, const void* aad, Size aad_len,
                const void* plain, Size len, void* out) noexcept override;

    Status open(uint64_t nonce, const void* aad, Size aad_len,
                const void* cipher, Size len, void* out,
                Size& plain_len) noexcept override;

    Status open_legacy(uint64_t nonce, const void* aad, Size aad_len,
                       const void* cipher, Size len, void* out,
                       Size& plain_len) noexcept override;

private:
    void iv_from_nonce(uint64_t nonce, uint8_t iv[16]) const noexcept;
    Status open_impl(uint64_t nonce, const void* aad, Size aad_len,
                     const void* cipher, Size len, void* out,
                     Size& plain_len, bool legacy) noexcept;

    uint8_t aes_key_[16]{};
    uint8_t mac_key_[16]{};
};

}
