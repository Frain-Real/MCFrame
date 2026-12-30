// DES и Triple-DES (3DES/EDE) в режимах ECB, CBC, CTR.
#pragma once

#include "crypto_utils.hpp"

#include <cstddef>
#include <cstdint>

namespace embed {
namespace crypto {

/// Одиночный DES (FIPS 46-3) для legacy-протоколов. Для новых задач нельзя:
/// 56-битный ключ перебирается за сутки на бытовой видеокарте.
class Des {
public:
    static constexpr Size BlockSize = 8u;
    static constexpr Size KeyBytes  = 8u;

    /// Ключ копируется; nullptr ⇒ объект невалиден (encrypt_block — no-op).
    explicit Des(const uint8_t key[KeyBytes]) noexcept;

    Des(const Des&)            = delete;
    Des& operator=(const Des&) = delete;

    bool valid() const noexcept { return valid_; }

    /// Зашифровать один блок (8 байт) на месте.
    void encrypt_block(uint8_t block[BlockSize]) const noexcept;

    /// Расшифровать один блок (8 байт) на месте.
    void decrypt_block(uint8_t block[BlockSize]) const noexcept;

    /// Затереть раундовые ключи.
    void clear() noexcept;

private:
    uint64_t subkeys_[16];
    bool     valid_;
};

/// Triple-DES (EDE: шифр — расшифрование — шифр), блок 8 байт.
/// Ключ — 24 байта (16: K3 = K1; 8: сводится к одиночному DES).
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

    /// Двухключевой 3DES: K3 = K1.
    Tdes(const uint8_t key1[KeyBytes],
         const uint8_t key2[KeyBytes]) noexcept;

    /// Один ключ: EDE с одинаковыми ключами сводится к одиночному DES.
    explicit Tdes(const uint8_t key[KeyBytes]) noexcept;

    ~Tdes() noexcept { clear(); }

    Tdes(const Tdes&)            = delete;
    Tdes& operator=(const Tdes&) = delete;

    bool valid() const noexcept { return valid_; }

    /// Размер шифротекста; PKCS#7 всегда добавляет минимум один байт.
    static constexpr Size encrypted_size(Size data_len) noexcept {
        return pkcs7_padded_size(data_len, BlockSize);
    }

    /// ivOrNonce — IV для CBC или счётчик для CTR (8 байт), для ECB игнорируется.
    /// Status::InvalidArg — неверные указатели/IV/ключ, NoMemory — мало output.
    Status encrypt(const uint8_t* input, Size input_len,
                   uint8_t* output, Size output_cap,
                   Size* output_len,
                   Mode mode, const uint8_t* ivOrNonce = nullptr) const noexcept;

    /// Снять padding; Status::Corruption — неверный ключ/IV или порча данных.
    Status decrypt(const uint8_t* input, Size input_len,
                   uint8_t* output, Size output_cap,
                   Size* output_len,
                   Mode mode, const uint8_t* ivOrNonce = nullptr) const noexcept;

    /// «Сырой» TDES-EDE без режима и padding'а (один блок 8 байт, на месте).
    void encrypt_block(uint8_t block[BlockSize]) const noexcept;
    void decrypt_block(uint8_t block[BlockSize]) const noexcept;

    void clear() noexcept;

private:
    Des des1_;
    Des des2_;
    Des des3_;
    bool valid_;
};

} // namespace crypto
} // namespace embed
