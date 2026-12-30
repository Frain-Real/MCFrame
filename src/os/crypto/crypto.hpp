// Единая точка входа модуля криптографии MCFrame.
// Модули: random (CSPRNG ChaCha20), crc, sha2, sha3, hmac, aes, tdes,
// rsa (учебный), ecc (ECDH secp256k1/P-256), ecies (ECDH+SHA-256-KDF+HMAC).
// Правила: ошибки — Status, ёмкость выходных буферов явная; секреты
// затираются; порядок байт фиксирован; без исключений, динамической памяти
// и виртуальных функций. Для ключей нужен CSPRNG, засеянный энтропией.
#pragma once

#include "crypto_utils.hpp"
#include "random.hpp"
#include "crc.hpp"
#include "sha2.hpp"
#include "sha3.hpp"
#include "hmac.hpp"
#include "aes.hpp"
#include "tdes.hpp"
#include "rsa.hpp"
#include "ecc.hpp"
#include "ecdsa.hpp"
#include "ecies.hpp"
