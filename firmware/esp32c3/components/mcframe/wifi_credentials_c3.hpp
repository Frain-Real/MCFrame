// Wi-Fi credentials for ESP32-C3: validation, RAM state and secure NVS storage.
#pragma once

#include "os/common.hpp"

namespace embed::c3 {

constexpr Size kSsidMax = 32u;
constexpr Size kPasswordMax = 64u;

enum class CredError : uint8_t {
    Ok = 0,
    SsidEmpty,
    SsidTooLong,
    SsidBadChar,
    PasswordEmpty,
    PasswordTooShort,
    PasswordTooLong,
    PasswordBadChar,
    PasswordBadHex,
};

CredError check_ssid(const char* ssid, Size len) noexcept;
CredError check_password(const char* password, Size len) noexcept;
CredError check_credentials(const char* ssid, Size ssid_len,
                            const char* password, Size password_len) noexcept;
const char* credential_error(CredError err) noexcept;

struct WifiCredentials {
    char ssid[kSsidMax + 1u]{};
    char password[kPasswordMax + 1u]{};
};

WifiCredentials& current_credentials() noexcept;
void load_credentials() noexcept;

enum class SaveResult : uint8_t { Ok, Invalid, HardwareError, PasswordNotPersisted };
SaveResult save_credentials(const WifiCredentials& creds) noexcept;
bool nvs_encryption_enabled() noexcept;

} // namespace embed::c3
