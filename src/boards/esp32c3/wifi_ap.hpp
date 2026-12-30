// Проверка SSID/пароля WPA2 и генерация AP-кредов ESP32-C3.
// Заголовок не зависит от ESP-IDF, чтобы правила проверялись host-тестами.
#pragma once

#include "os/common.hpp"

namespace embed::esp32c3 {

constexpr Size kWifiSsidMax = 32u;
constexpr Size kWifiPasswordMin = 8u;
constexpr Size kWifiPasswordMax = 64u;
constexpr Size kApPasswordLength = 12u;

inline bool wifi_valid_ssid(const char* ssid, Size len) noexcept {
    if (ssid == nullptr || len == 0u || len > kWifiSsidMax) return false;
    for (Size i = 0u; i < len; ++i) {
        const unsigned char ch = static_cast<unsigned char>(ssid[i]);
        if (ch < 0x20u || ch == 0x7Fu) return false;
    }
    return true;
}

inline bool wifi_valid_wpa2_password(const char* password, Size len) noexcept {
    if (password == nullptr || len < kWifiPasswordMin || len > kWifiPasswordMax) return false;
    if (len == kWifiPasswordMax) {
        for (Size i = 0u; i < len; ++i) {
            const char c = password[i];
            const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                             (c >= 'A' && c <= 'F');
            if (!hex) return false;
        }
        return true;
    }
    for (Size i = 0u; i < len; ++i) {
        const unsigned char ch = static_cast<unsigned char>(password[i]);
        if (ch < 0x20u || ch > 0x7Eu) return false;
    }
    return true;
}

// 12 символов по 5 бит: алфавит из 32 знаков, смещение не даёт bias.
inline void derive_ap_password(char out[kApPasswordLength + 1u], uint64_t entropy) noexcept {
    static constexpr char kAlphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    for (Size i = 0u; i < kApPasswordLength; ++i) {
        out[i] = kAlphabet[(entropy >> (5u * i)) & 0x1Fu];
    }
    out[kApPasswordLength] = '\0';
}

// prefix + '-' + 4 hex-цифры; возвращает длину результата.
inline Size format_ap_ssid(char* out, Size cap, const char* prefix, uint32_t suffix) noexcept {
    if (out == nullptr || cap == 0u) return 0u;
    if (prefix == nullptr || prefix[0] == '\0') prefix = "MCFrame-C3";
    static constexpr char kHex[] = "0123456789ABCDEF";
    if (cap < 6u) {
        Size n = 0u;
        for (Size i = 0u; prefix[i] != '\0' && n + 1u < cap; ++i) out[n++] = prefix[i];
        out[n] = '\0';
        return n;
    }
    const Size max_prefix = cap - 6u;
    Size n = 0u;
    for (Size i = 0u; prefix[i] != '\0' && n < max_prefix; ++i) out[n++] = prefix[i];
    out[n++] = '-';
    out[n++] = kHex[(suffix >> 12) & 0x0Fu];
    out[n++] = kHex[(suffix >> 8) & 0x0Fu];
    out[n++] = kHex[(suffix >> 4) & 0x0Fu];
    out[n++] = kHex[suffix & 0x0Fu];
    out[n] = '\0';
    return n;
}

} // namespace embed::esp32c3
