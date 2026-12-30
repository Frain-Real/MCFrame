#include "wifi_credentials_c3.hpp"
#include "board.hpp"
#include <cstring>

namespace embed::c3 {
namespace {

constexpr char kDefaultSsid[] = "MCFrame-C3";
constexpr char kDefaultPassword[] = "mcframe123";

bool is_hex_char(char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

void copy_defaults(WifiCredentials& out) noexcept {
    out = WifiCredentials{};
    std::memcpy(out.ssid, kDefaultSsid, sizeof(kDefaultSsid));
    std::memcpy(out.password, kDefaultPassword, sizeof(kDefaultPassword));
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
    copy_defaults(cur);

#if defined(CONFIG_NVS_ENCRYPTION) && CONFIG_NVS_ENCRYPTION
    char ssid[kSsidMax + 1u]{};
    char password[kPasswordMax + 1u]{};
    Size ssid_len = 0u;
    Size password_len = 0u;
    const bool have = board::nvs().read("wifi_ssid", ssid, kSsidMax, ssid_len) == Status::Ok
        && board::nvs().read("wifi_pass", password, kPasswordMax, password_len) == Status::Ok
        && check_credentials(ssid, ssid_len, password, password_len) == CredError::Ok;
    if (have) {
        std::memcpy(cur.ssid, ssid, ssid_len);
        cur.ssid[ssid_len] = '\0';
        std::memcpy(cur.password, password, password_len);
        cur.password[password_len] = '\0';
        return;
    }
#endif
    (void)board::nvs().erase("wifi_pass");
    (void)board::nvs().erase("wifi_ssid");
}

SaveResult save_credentials(const WifiCredentials& creds) noexcept {
    const Size ssid_len = std::strlen(creds.ssid);
    const Size password_len = std::strlen(creds.password);
    if (check_credentials(creds.ssid, ssid_len, creds.password, password_len) != CredError::Ok) {
        return SaveResult::Invalid;
    }
#if defined(CONFIG_NVS_ENCRYPTION) && CONFIG_NVS_ENCRYPTION
    if (board::nvs().write("wifi_ssid", creds.ssid, ssid_len) != Status::Ok) {
        return SaveResult::HardwareError;
    }
    if (board::nvs().write("wifi_pass", creds.password, password_len) != Status::Ok) {
        return SaveResult::HardwareError;
    }
    return SaveResult::Ok;
#else
    (void)board::nvs().erase("wifi_pass");
    (void)board::nvs().erase("wifi_ssid");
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
