// DES и Triple-DES (3DES/EDE) в режимах ECB, CBC, CTR.
#pragma once

#include "crypto_utils.hpp"

#include <cstddef>
#include <cstdint>

namespace embed {
namespace crypto {

/// Одиночный DES (FIPS 46-3) для legacy: 56-битный ключ перебирается за сутки на бытовой видеокарте.
class Des {
public:
    static constexpr Size BlockSize = 8u;
    static constexpr Size KeyBytes  = 8u;

    /// Ключ копируется; nullptr ⇒ объект невалиден (encrypt_block — no-op).
    explicit Des(const uint8_t key[KeyBytes]) noexcept;

    Des(const Des&)            = delete;
    Des& operator=(const Des&) = delete;

    bool valid() const noexcept { return valid_; }

    void encrypt_block(uint8_t block[BlockSize]) const noexcept;

    void decrypt_block(uint8_t block[BlockSize]) const noexcept;

    void clear() noexcept;

private:
    uint64_t subkeys_[16];
    bool     valid_;
};

/// Triple-DES (EDE), блок 8 байт; ключ 24 байта (16: K3 = K1; 8: сводится к DES).
class Tdes {
public:
    static constexpr Size BlockSize = 8u;
    static constexpr Size KeyBytes  = 8u;

    enum class Mode {
        Ecb,
        Cbc,
        Ctr
    };

    Tdes(const uint8_t key1[KeyBytes],
         const uint8_t key2[KeyBytes],
         const uint8_t key3[KeyBytes]) noexcept;

    Tdes(const uint8_t key1[KeyBytes],
         const uint8_t key2[KeyBytes]) noexcept;

    explicit Tdes(const uint8_t key[KeyBytes]) noexcept;

    ~Tdes() noexcept { clear(); }

    Tdes(const Tdes&)            = delete;
    Tdes& operator=(const Tdes&) = delete;

    bool valid() const noexcept { return valid_; }

    /// Размер шифротекста; PKCS#7 всегда добавляет минимум один байт.
    static constexpr Size encrypted_size(Size data_len) noexcept {
        return pkcs7_padded_size(data_len, BlockSize);
    }

    /// ivOrNonce — IV для CBC или счётчик для CTR (8 байт), для ECB игнорируется; InvalidArg/NoMemory — ошибки.
    Status encrypt(const uint8_t* input, Size input_len,
                   uint8_t* output, Size output_cap,
                   Size* output_len,
                   Mode mode, const uint8_t* ivOrNonce = nullptr) const noexcept;

    /// Снять padding; Status::Corruption — неверный ключ/IV или порча данных.
    Status decrypt(const uint8_t* input, Size input_len,
                   uint8_t* output, Size output_cap,
                   Size* output_len,
                   Mode mode, const uint8_t* ivOrNonce = nullptr) const noexcept;

    void encrypt_block(uint8_t block[BlockSize]) const noexcept;
    void decrypt_block(uint8_t block[BlockSize]) const noexcept;

    void clear() noexcept;

private:
    Des des1_;
    Des des2_;
    Des des3_;
    bool valid_;
};

}
}
