// CSPRNG на ChaCha20 (RFC 8439). Наследует стойкость зерна: источника
// энтропии в модуле нет, его подаёт платформа в seed(). Пока seed() не
// вызван, ready() == false, а fill()/next_*() возвращают нули.
#pragma once

#include "crypto_utils.hpp"

#include <cstddef>
#include <cstdint>

namespace embed {
namespace crypto {

class Rng {
public:
    static constexpr Size KeySize   = 32u;
    static constexpr Size NonceSize = 12u;
    static constexpr Size BlockSize = 64u;

    Rng() noexcept { clear(); }

    Rng(const Rng&)            = delete;
    Rng& operator=(const Rng&) = delete;

    /// nonce == nullptr ⇒ нулевой nonce; для каждого сеанса нужен свой
    /// nonce, иначе поток ключа повторяется.
    void seed(const uint8_t key[KeySize], const uint8_t nonce[NonceSize] = nullptr) noexcept;

    /// Разложить 8 слов энтропии в 32-байтовый ключ (little-endian).
    static void seed_from_words(uint8_t key_out[KeySize],
                                const uint32_t words[8]) noexcept;

    /// Забыть состояние: генератор снова не готов, ключ затирается.
    void clear() noexcept;

    bool ready() const noexcept { return ready_; }

    /// Заполнить буфер потоком генератора.
    void fill(void* out, Size len) noexcept;

    /// Следующее 32/64-битное слово.
    uint32_t next_u32() noexcept;
    uint64_t next_u64() noexcept;

    /// Равномерное целое из [0, bound) без modulo bias; false при bound == 0
    /// или незасеянном генераторе.
    bool next_below(uint32_t bound, uint32_t* out) noexcept;

    /// Случайное целое из [min, max] включительно.
    bool next_range(uint32_t min, uint32_t max, uint32_t* out) noexcept;

private:
    uint32_t state_[16];    // constants|key|counter|nonce (RFC 8439)
    uint8_t  buffer_[BlockSize];
    Size     available_;
    bool     ready_;

    /// Следующий блок потока (64 байта) в buffer_.
    void refill() noexcept;
};

} // namespace crypto
} // namespace embed
