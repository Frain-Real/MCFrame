#pragma once

#ifndef MCFRAME_CRC_SMALL
#define MCFRAME_CRC_SMALL 0
#endif

#include "crypto_utils.hpp"

#include <cstddef>
#include <cstdint>

namespace embed {
namespace crypto {

// Табличный CRC, таблица считается на этапе компиляции.
// Poly — в неотражённой записи (CRC-32: 0x04C11DB7, не 0xEDB88320);
// Reflected включает refin=refout, полином разворачивается внутри.
// Init/XorOut маскируются по ширине Word.
template <typename Word, uint32_t Poly, uint32_t Init, uint32_t XorOut,
          bool Reflected = false>
struct Crc {
    static_assert(sizeof(Word) == 1 || sizeof(Word) == 2 || sizeof(Word) == 4,
                  "Crc: ширина должна быть 8, 16 или 32 бита");

    static constexpr uint32_t width_bits = static_cast<uint32_t>(8u * sizeof(Word));

    /// Маска ширины: 0xFF, 0xFFFF или 0xFFFFFFFF.
    static constexpr uint32_t mask() noexcept {
        return (width_bits >= 32u) ? 0xFFFFFFFFu : ((1u << width_bits) - 1u);
    }

    static constexpr uint32_t init_value_raw() noexcept { return Init & mask(); }
    static constexpr uint32_t xor_out_raw()  noexcept { return XorOut & mask(); }

    static constexpr uint32_t reverse_bits(uint32_t v, uint32_t bits) noexcept {
        uint32_t r = 0u;
        for (uint32_t i = 0; i < bits; ++i) {
            r = (r << 1) | ((v >> i) & 1u);
        }
        return r;
    }

    static constexpr uint32_t effective_poly() noexcept {
        return Reflected ? reverse_bits(Poly & mask(), width_bits) : (Poly & mask());
    }

private:
    static constexpr uint32_t msb_mask() noexcept {
        return (width_bits >= 32u) ? 0x80000000u : (1u << (width_bits - 1u));
    }

    /// Один шаг сдвига по байту (8 тактов) для значения таблицы.
    /// Для неотражённого варианта индекс сдвигается в СТАРШИЕ биты ширины
    /// (для CRC-8 сдвиг нулевой).
    static constexpr uint32_t table_entry(uint32_t index) noexcept {
        uint32_t t = Reflected ? index : (index << (width_bits - 8u));
        for (int i = 0; i < 8; ++i) {
            if constexpr (Reflected) {
                t = (t & 1u) ? ((t >> 1) ^ effective_poly()) : (t >> 1);
            } else {
                t = (t & msb_mask()) ? ((t << 1) ^ effective_poly()) : (t << 1);
            }
            t &= mask();
        }
        return t;
    }

    struct Table {
        Word data[256];
        constexpr Table() noexcept : data{} {
            for (uint32_t i = 0; i < 256u; ++i) {
                data[i] = static_cast<Word>(table_entry(i));
            }
        }
        constexpr Word operator[](uint32_t i) const noexcept { return data[i]; }
    };

public:
    static constexpr Table table{};

    static constexpr Word init() noexcept {
        return static_cast<Word>(init_value_raw());
    }

    static constexpr Word finish(Word crc) noexcept {
        return static_cast<Word>(static_cast<uint32_t>(crc) ^ xor_out_raw());
    }

    /// Продолжить вычисление: crc — «сырое» состояние из init().
    static Word update(Word crc, const void* data, Size len) noexcept {
        uint32_t c = static_cast<uint32_t>(crc) & mask();
        if (data == nullptr) {
            return static_cast<Word>(c);
        }
        const uint8_t* bytes = static_cast<const uint8_t*>(data);

#if MCFRAME_CRC_SMALL
        // Битовая версия без таблицы 1 КБ: нужна 16-КБ загрузчику F4.
        for (Size i = 0; i < len; ++i) {
            if constexpr (Reflected) {
                c ^= bytes[i];
                for (int b = 0; b < 8; ++b) {
                    c = (c & 1u) ? ((c >> 1) ^ effective_poly()) : (c >> 1);
                }
            } else {
                c ^= static_cast<uint32_t>(bytes[i]) << (width_bits - 8u);
                for (int b = 0; b < 8; ++b) {
                    c = (c & msb_mask()) ? ((c << 1) ^ effective_poly()) : (c << 1);
                }
            }
            c &= mask();
        }
#else
        if constexpr (Reflected) {
            for (Size i = 0; i < len; ++i) {
                c = (c >> 8) ^ static_cast<uint32_t>(table[(c ^ bytes[i]) & 0xFFu]);
            }
        } else {
            const uint32_t shift = width_bits - 8u;
            for (Size i = 0; i < len; ++i) {
                c = ((c << 8) ^ static_cast<uint32_t>(
                         table[((c >> shift) ^ bytes[i]) & 0xFFu])) & mask();
            }
        }
#endif
        return static_cast<Word>(c);
    }

    /// Status::InvalidArg при result == nullptr или data == nullptr и len > 0.
    static Status calculate(Word* result, Size len, const void* data) noexcept {
        if (result == nullptr) {
            return Status::InvalidArg;
        }
        if (data == nullptr && len > 0u) {
            return Status::InvalidArg;
        }
        *result = finish(update(init(), data, len));
        return Status::Ok;
    }

    static Word compute(const void* data, Size len) noexcept {
        return finish(update(init(), data, len));
    }
};

// Пресеты. Значения Init/XorOut — из каталога CRC (reveng).

/// CRC-8/SMBUS: poly 0x07, init 0x00, xorout 0x00. «123456789» = 0xF4.
using Crc8SMBus = Crc<uint8_t, 0x07u, 0x00u, 0x00u>;

/// CRC-8/ROHC: отражённый, poly 0x07, init 0xFF. «123456789» = 0xD0.
using Crc8Rohc = Crc<uint8_t, 0x07u, 0xFFu, 0x00u, true>;

/// CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF. «123456789» = 0x29B1.
using Crc16CcittFalse = Crc<uint16_t, 0x1021u, 0xFFFFu, 0x0000u>;

/// CRC-16/MODBUS: отражённый, poly 0x8005. «123456789» = 0x4B37.
using Crc16Modbus = Crc<uint16_t, 0x8005u, 0xFFFFu, 0x0000u, true>;

/// CRC-16/ARC: отражённый, poly 0x8005, init 0. «123456789» = 0xBB3D.
using Crc16Arc = Crc<uint16_t, 0x8005u, 0x0000u, 0x0000u, true>;

/// CRC-32/MPEG-2 — то, что считает аппаратный CRC STM32; «123456789» = 0x0376E6E7.
using Crc32Mpeg2 = Crc<uint32_t, 0x04C11DB7u, 0xFFFFFFFFu, 0x00000000u>;

/// Псевдоним аппаратного CRC32 STM32F1.
using Crc32Stm32 = Crc32Mpeg2;

/// CRC-32/ISO-HDLC (zlib/PNG/gzip/Ethernet); «123456789» = 0xCBF43926.
using Crc32Zlib = Crc<uint32_t, 0x04C11DB7u, 0xFFFFFFFFu, 0xFFFFFFFFu, true>;

} // namespace crypto
} // namespace embed
