#include "wifi_credentials_c3.hpp"
#include "board.hpp"
#include <cstring>

namespace embed::c3 {
namespace {

bool is_hex_char(char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

uint32_t cred_crc(const char* ssid, Size ssid_len,
                  const char* password, Size password_len) noexcept {
    uint32_t h = 2166136261u;
    for (Size i = 0u; i < ssid_len; ++i) {
        h ^= static_cast<uint8_t>(ssid[i]);
        h *= 16777619u;
    }
    h ^= 0xFFu;
    h *= 16777619u;
    for (Size i = 0u; i < password_len; ++i) {
        h ^= static_cast<uint8_t>(password[i]);
        h *= 16777619u;
    }
    return h;
}

void store_u32(uint8_t out[4], uint32_t v) noexcept {
    out[0] = static_cast<uint8_t>(v & 0xFFu);
    out[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    out[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    out[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

void erase_all_credentials() noexcept {
    (void)board::nvs().erase("wifi_crc");
    (void)board::nvs().erase("wifi_pass");
    (void)board::nvs().erase("wifi_ssid");
}

} // namespace

CredError check_ssid(const char* ssid, Size len) noexcept {
    if (ssid == nullptr || len == 0u) return CredError::SsidEmpty;
    if (len > kSsidMax) return CredError::SsidTooLong;
    for (Size i = 0u; i < len; ++i) {
        const unsigned char ch = static_cast<unsigned char>(ssid[i]);
        if (ch < 0x20u || ch == 0x7Fu) return CredError::SsidBadChar;
    }
    return CredError::Ok;
}

CredError check_password(const char* password, Size len) noexcept {
    if (password == nullptr || len == 0u) return CredError::PasswordEmpty;
    if (len > kPasswordMax) return CredError::PasswordTooLong;
    if (len == kPasswordMax) {
        for (Size i = 0u; i < len; ++i) {
            if (!is_hex_char(password[i])) return CredError::PasswordBadHex;
        }
        return CredError::Ok;
    }
    if (len < 8u) return CredError::PasswordTooShort;
    for (Size i = 0u; i < len; ++i) {
        const unsigned char ch = static_cast<unsigned char>(password[i]);
        if (ch < 0x20u || ch > 0x7Eu) return CredError::PasswordBadChar;
    }
    return CredError::Ok;
}

CredError check_credentials(const char* ssid, Size ssid_len,
                            const char* password, Size password_len) noexcept {
    const CredError s = check_ssid(ssid, ssid_len);
    if (s != CredError::Ok) return s;
    return check_password(password, password_len);
}

const char* credential_error(CredError err) noexcept {
    switch (err) {
        case CredError::Ok: return "ok";
        case CredError::SsidEmpty: return "SSID must be 1..32 bytes";
        case CredError::SsidTooLong: return "SSID too long (max 32 bytes)";
        case CredError::SsidBadChar: return "SSID contains control characters";
        case CredError::PasswordEmpty: return "password required (8..64 characters)";
        case CredError::PasswordTooShort: return "password too short (min 8 characters)";
        case CredError::PasswordTooLong: return "password too long (max 64 characters)";
        case CredError::PasswordBadChar: return "password must be printable ASCII (32..126)";
        case CredError::PasswordBadHex: return "64-character password must be 64 hex digits";
    }
    return "invalid credentials";
}

WifiCredentials& current_credentials() noexcept {
    static WifiCredentials creds;
    return creds;
}

void load_credentials() noexcept {
    WifiCredentials& cur = current_credentials();
    // Свежее устройство не имеет STA-кредов: AP-пароль по умолчанию и
    // попытка подключиться к самому себе больше не зашиты в прошивку.
    cur = WifiCredentials{};

#if defined(CONFIG_NVS_ENCRYPTION) && CONFIG_NVS_ENCRYPTION
    char ssid[kSsidMax + 1u]{};
    char password[kPasswordMax + 1u]{};
    Size ssid_len = 0u;
    Size password_len = 0u;
    bool have = board::nvs().read("wifi_ssid", ssid, kSsidMax, ssid_len) == Status::Ok
        && board::nvs().read("wifi_pass", password, kPasswordMax, password_len) == Status::Ok
        && check_credentials(ssid, ssid_len, password, password_len) == CredError::Ok;
    if (have) {
        const uint32_t crc = cred_crc(ssid, ssid_len, password, password_len);
        uint8_t stored[4]{};
        Size stored_len = 0u;
        const Status crc_status = board::nvs().read("wifi_crc", stored, sizeof(stored), stored_len);
        if (crc_status == Status::Ok) {
            const uint32_t value = static_cast<uint32_t>(stored[0]) |
                                   (static_cast<uint32_t>(stored[1]) << 8) |
                                   (static_cast<uint32_t>(stored[2]) << 16) |
                                   (static_cast<uint32_t>(stored[3]) << 24);
            have = (stored_len == sizeof(stored)) && (value == crc);
        } else if (crc_status == Status::NotFound) {
            // Миграция старых записей: пара валидна, добавляем контрольную сумму.
            uint8_t bytes[4]{};
            store_u32(bytes, crc);
            (void)board::nvs().write("wifi_crc", bytes, sizeof(bytes));
        } else {
            have = false;
        }
    }
    if (have) {
        std::memcpy(cur.ssid, ssid, ssid_len);
        cur.ssid[ssid_len] = '\0';
        std::memcpy(cur.password, password, password_len);
        cur.password[password_len] = '\0';
        return;
    }
#endif
    erase_all_credentials();
}

SaveResult save_credentials(const WifiCredentials& creds) noexcept {
    const Size ssid_len = std::strlen(creds.ssid);
    const Size password_len = std::strlen(creds.password);
    if (check_credentials(creds.ssid, ssid_len, creds.password, password_len) != CredError::Ok) {
        return SaveResult::Invalid;
    }
#if defined(CONFIG_NVS_ENCRYPTION) && CONFIG_NVS_ENCRYPTION
    // Пароль, SSID и CRC пишутся как единая пара: при сбое любой записи
    // стираем всё, чтобы после перезагрузки не поднялись смешанные креды.
    uint8_t crc_bytes[4]{};
    store_u32(crc_bytes, cred_crc(creds.ssid, ssid_len, creds.password, password_len));
    bool ok = board::nvs().write("wifi_pass", creds.password, password_len) == Status::Ok;
    if (ok) ok = board::nvs().write("wifi_ssid", creds.ssid, ssid_len) == Status::Ok;
    if (ok) ok = board::nvs().write("wifi_crc", crc_bytes, sizeof(crc_bytes)) == Status::Ok;
    if (!ok) {
        erase_all_credentials();
        return SaveResult::HardwareError;
    }
    return SaveResult::Ok;
#else
    erase_all_credentials();
    return SaveResult::PasswordNotPersisted;
#endif
}

bool nvs_encryption_enabled() noexcept {
#if defined(CONFIG_NVS_ENCRYPTION) && CONFIG_NVS_ENCRYPTION
    return true;
#else
    return false;
#endif
}

} // namespace embed::c3
