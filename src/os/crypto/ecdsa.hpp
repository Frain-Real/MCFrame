// crypto/ecdsa.hpp
// ECDSA над P-256 (secp256r1): подпись r||s (64 байта), ключ X||Y (64 байта).
// Сообщение хэшируется SHA-256; арифметика — на существующем EccField.
#pragma once

#include "crypto_utils.hpp"

#include <cstdint>

namespace embed {
namespace crypto {

constexpr Size EcdsaP256SignatureBytes = 64u;
constexpr Size EcdsaP256PublicKeyBytes = 64u;
constexpr Size EcdsaP256PrivateKeyBytes = 32u;

class EcdsaP256 {
public:
    /// Проверить подпись сообщения (SHA-256 считается внутри).
    static bool verify(const uint8_t public_key[EcdsaP256PublicKeyBytes],
                       const uint8_t* message, Size message_len,
                       const uint8_t signature[EcdsaP256SignatureBytes]) noexcept;

    /// Проверить подпись уже готового SHA-256 дайджеста.
    static bool verify_digest(const uint8_t public_key[EcdsaP256PublicKeyBytes],
                              const uint8_t digest[32],
                              const uint8_t signature[EcdsaP256SignatureBytes]) noexcept;

    /// Подписать сообщение. Для тестов и вспомогательных утилит (не
    /// constant-time); nonce задаёт детерминированный k, nullptr — вывести k
    /// из ключа и сообщения.
    static bool sign(const uint8_t private_key[EcdsaP256PrivateKeyBytes],
                     const uint8_t* message, Size message_len,
                     uint8_t signature[EcdsaP256SignatureBytes],
                     const uint8_t* nonce = nullptr) noexcept;

    /// Публичный ключ X||Y = d·G.
    static bool derive_public_key(const uint8_t private_key[EcdsaP256PrivateKeyBytes],
                                  uint8_t public_key[EcdsaP256PublicKeyBytes]) noexcept;

    /// 0 < x,y < p и точка лежит на кривой P-256.
    static bool is_valid_public_key(const uint8_t public_key[EcdsaP256PublicKeyBytes]) noexcept;
};

} // namespace crypto
} // namespace embed
