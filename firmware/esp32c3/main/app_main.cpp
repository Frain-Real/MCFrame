// ESP32-C3 application: NVS, WiFi AP+STA, BLE peripheral GATT, UART shell.
#include "board.hpp"
#include "boards/common/shell_board.hpp"
#include "boards/esp32c3/ble_esp.hpp"
#include "wifi_credentials_c3.hpp"
#include "shell_c3.hpp"
#include "os/kernel/kernel_api.hpp"
#include "os/shell/shell.hpp"

#include "esp_log.h"
#include "esp_system.h"
#include "esp_partition.h"
#include "nvs_flash.h"
#include "esp_ota_ops.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <cstdio>
#include <cstring>

extern "C" bool mcframe_c3_watchdog_add(void* task_handle);
extern "C" bool mcframe_c3_power_init(void);

namespace {

using embed::Status;

constexpr char kTag[] = "mcframe";

embed::shell::Console g_shell;
embed::kernel::task   g_shell_task;
StackType_t           g_shell_stack[4096];

constexpr uint8_t kBleQueueDepth = 8u;

struct BleWriteRequest {
    uint16_t attr = 0u;
    uint8_t  len = 0u;
    char     data[65]{};
};

QueueHandle_t g_ble_queue = nullptr;
StaticQueue_t g_ble_queue_storage{};
BleWriteRequest g_ble_queue_buf[kBleQueueDepth]{};
TaskHandle_t g_ble_task = nullptr;
StaticTask_t g_ble_task_storage{};
StackType_t g_ble_task_stack[6144]{};

embed::hal::NetworkConfig g_net_cfg{};
embed::hal::BleConfig g_ble_cfg{};
Status g_wifi_status = Status::Unavailable;
Status g_ble_status = Status::Unavailable;
uint32_t g_next_retry_ms = 0u;
bool g_wifi_subscribed = false;
bool g_onboarding_shown = false;

void shell_write(void* /*ctx*/, const char* text) noexcept {
    if (text == nullptr) return;
    embed::Size len = 0u;
    while (text[len] != '\0') ++len;
    embed::Size written = 0u;
    (void)board::console().write(text, len, written, 100u);
}

void console_write_line(const char* text) noexcept {
    if (text == nullptr) return;
    embed::Size len = 0u;
    while (text[len] != '\0') ++len;
    embed::Size written = 0u;
    (void)board::console().write(text, len, written, 100u);
}

void ble_event(void* /*ctx*/, const embed::hal::BleEvent& e) noexcept {
    switch (e.kind) {
        case embed::hal::BleEvent::Kind::Passkey: {
            char buf[48]{};
            (void)std::snprintf(buf, sizeof(buf), "ble: passkey %06ld\n",
                                static_cast<long>(e.code));
            console_write_line(buf);
            ESP_LOGI(kTag, "BLE passkey %06ld", static_cast<long>(e.code));
            break;
        }
        case embed::hal::BleEvent::Kind::Connected:
            ESP_LOGI(kTag, "BLE connected handle=%u",
                     static_cast<unsigned>(e.conn_handle));
            break;
        case embed::hal::BleEvent::Kind::Disconnected:
            ESP_LOGI(kTag, "BLE disconnected handle=%u",
                     static_cast<unsigned>(e.conn_handle));
            break;
        case embed::hal::BleEvent::Kind::Secured:
            if (e.code != 0) {
                ESP_LOGW(kTag, "BLE security failed: %ld", static_cast<long>(e.code));
            }
            break;
        default: break;
    }
}

void ble_write(void* /*ctx*/, uint16_t attr, const void* data, embed::Size len) noexcept {
    if (g_ble_queue == nullptr) return;
    BleWriteRequest req{};
    req.attr = attr;
    if (data != nullptr && len > 0u) {
        const embed::Size n = len > sizeof(req.data) - 1u ? sizeof(req.data) - 1u : len;
        std::memcpy(req.data, data, n);
        req.len = static_cast<uint8_t>(n);
    }
    if (attr != 3u && req.len == 0u) return;
    if (xQueueSend(g_ble_queue, &req, 0u) != pdTRUE) {
        ESP_LOGE(kTag, "BLE provisioning queue full (attr %u)", static_cast<unsigned>(attr));
        embed::esp32c3::ble_provisioning_status("err: busy");
    }
}

void apply_ble_write(const BleWriteRequest& req) noexcept {
    if (!board::ble().provisioning_enabled()) {
        embed::esp32c3::ble_provisioning_status("err: closed");
        return;
    }
    auto& creds = embed::c3::current_credentials();
    if (req.attr == 3u) {
        const embed::Size ssid_len = std::strlen(creds.ssid);
        const embed::Size pass_len = std::strlen(creds.password);
        const embed::c3::CredError err =
            embed::c3::check_credentials(creds.ssid, ssid_len, creds.password, pass_len);
        if (err != embed::c3::CredError::Ok) {
            ESP_LOGE(kTag, "BLE provisioning rejected: %s", embed::c3::credential_error(err));
            embed::esp32c3::ble_provisioning_status("err: credentials");
            return;
        }
        embed::hal::NetworkConfig cfg{};
        cfg.ssid = creds.ssid;
        cfg.password = creds.password;
        if (board::wifi().reconfigure(cfg) != embed::Status::Ok) {
            ESP_LOGE(kTag, "BLE provisioning: WiFi reconfigure failed");
            embed::esp32c3::ble_provisioning_status("err: wifi apply");
            return;
        }
        const embed::c3::SaveResult saved = embed::c3::save_credentials(creds);
        if (saved == embed::c3::SaveResult::HardwareError) {
            ESP_LOGE(kTag, "BLE provisioning: NVS save failed");
            embed::esp32c3::ble_provisioning_status("err: nvs save");
            return;
        } else if (saved == embed::c3::SaveResult::PasswordNotPersisted) {
            ESP_LOGE(kTag, "BLE provisioning: password kept in RAM only (NVS encryption disabled)");
            embed::esp32c3::ble_provisioning_status("warn: ram only");
            return;
        } else if (saved == embed::c3::SaveResult::Invalid) {
            ESP_LOGE(kTag, "BLE provisioning: invalid credentials");
            embed::esp32c3::ble_provisioning_status("err: credentials");
            return;
        }
        embed::esp32c3::ble_provisioning_status("applied");
        ESP_LOGI(kTag, "provisioning applied via BLE");
        embed::shell::provisioning_applied();
        return;
    }
    const char* s = req.data;
    const embed::Size len = req.len;
    if (req.attr == 1u) {
        if (embed::c3::check_ssid(s, len) != embed::c3::CredError::Ok) {
            ESP_LOGE(kTag, "BLE provisioning: invalid SSID");
            embed::esp32c3::ble_provisioning_status("err: ssid");
            return;
        }
        for (embed::Size i = 0u; i < len; ++i) creds.ssid[i] = s[i];
        creds.ssid[len] = '\0';
        for (embed::Size i = len + 1u; i < sizeof(creds.ssid); ++i) creds.ssid[i] = '\0';
        embed::esp32c3::ble_provisioning_status("ssid ok");
    } else if (req.attr == 2u) {
        if (embed::c3::check_password(s, len) != embed::c3::CredError::Ok) {
            ESP_LOGE(kTag, "BLE provisioning: invalid password");
            embed::esp32c3::ble_provisioning_status("err: password");
            return;
        }
        for (embed::Size i = 0u; i < len; ++i) creds.password[i] = s[i];
        creds.password[len] = '\0';
        for (embed::Size i = len + 1u; i < sizeof(creds.password); ++i) creds.password[i] = '\0';
        embed::esp32c3::ble_provisioning_status("pass ok");
    }
}

void ble_worker(void* /*ctx*/) noexcept {
    BleWriteRequest req{};
    for (;;) {
        if (xQueueReceive(g_ble_queue, &req, portMAX_DELAY) == pdTRUE) {
            apply_ble_write(req);
        }
    }
}

void wifi_event(void* /*ctx*/, const embed::hal::NetEvent& e) noexcept {
    if (e.kind == embed::hal::NetEvent::Kind::GotIp) ESP_LOGI(kTag, "WiFi got IP");
    if (e.kind == embed::hal::NetEvent::Kind::Disconnected) ESP_LOGW(kTag, "WiFi disconnected");
}

Status normalize_init(Status st) noexcept {
    // Повторный init уже поднятой подсистемы — не ошибка для ретрая.
    return st == Status::AlreadyExists ? Status::Ok : st;
}

bool try_wifi_init() noexcept {
    const Status raw = board::wifi().init(g_net_cfg);
    const Status st = normalize_init(raw);
    g_wifi_status = st;
    embed::shell::set_init_status(g_wifi_status, g_ble_status);
    if (st != Status::Ok) {
        ESP_LOGE(kTag, "WiFi init failed: %s", embed::shell::status_name(st));
        return false;
    }
    if (!g_wifi_subscribed) {
        if (board::wifi().subscribe(&wifi_event, nullptr) == Status::Ok) {
            g_wifi_subscribed = true;
        } else {
            ESP_LOGW(kTag, "WiFi event subscribe failed");
        }
    }
    ESP_LOGI(kTag, "WiFi initialized");
    if (g_net_cfg.ssid != nullptr && g_net_cfg.ssid[0] != '\0') {
        const Status cs = board::wifi().connect();
        if (cs != Status::Ok) {
            ESP_LOGW(kTag, "WiFi connect failed: %s", embed::shell::status_name(cs));
        }
    }
    return true;
}

bool try_ble_init() noexcept {
    const Status raw = board::ble().init(g_ble_cfg);
    const Status st = normalize_init(raw);
    g_ble_status = st;
    embed::shell::set_init_status(g_wifi_status, g_ble_status);
    if (st != Status::Ok) {
        ESP_LOGE(kTag, "BLE init failed: %s", embed::shell::status_name(st));
        return false;
    }
    ESP_LOGI(kTag, "BLE initialized");
    return true;
}

void print_onboarding_if_needed() noexcept {
    if (g_onboarding_shown) return;
    if (g_net_cfg.ssid == nullptr || g_net_cfg.ssid[0] != '\0') return;
    g_onboarding_shown = true;
    console_write_line("onboarding: no WiFi credentials\n");
    console_write_line("  serial: run 'wifi' and enter SSID/password\n");
    console_write_line("  BLE: run 'ble prov 120', then write SSID/password\n");
    console_write_line("  check 'status' for init errors and provisioning state\n");
}

void retry_subsystems(uint32_t now_ms) noexcept {
    if (g_next_retry_ms == 0u) {
        g_next_retry_ms = now_ms + 5000u;
        return;
    }
    if (static_cast<int32_t>(now_ms - g_next_retry_ms) < 0) return;
    g_next_retry_ms = now_ms + 5000u;
    if (g_wifi_status != Status::Ok) (void)try_wifi_init();
    if (g_ble_status != Status::Ok) (void)try_ble_init();
    print_onboarding_if_needed();
}

void shell_task(void* /*ctx*/) noexcept {
    for (;;) {
        char c = '\0';
        embed::Size n = 0u;
        if (board::console().read(&c, 1u, n, 20u) == embed::Status::Ok && n == 1u) {
            if (!embed::shell::drop_lf_after_cr(c)) g_shell.feed(c);
        }
        embed::shell::wifi_scan_poll(g_shell);
        const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000);
        if (embed::shell::provisioning_expire(now_ms)) {
            ESP_LOGW(kTag, "BLE provisioning window expired");
        }
        retry_subsystems(now_ms);
        (void)esp_task_wdt_reset();
    }
}

void confirm_ota() noexcept {
    const esp_partition_t* running = esp_ota_get_running_partition();
    if (running == nullptr) return;
    esp_ota_img_states_t st{};
    if (esp_ota_get_state_partition(running, &st) != ESP_OK) return;
    if (st == ESP_OTA_IMG_PENDING_VERIFY) {
        if (esp_ota_mark_app_valid_cancel_rollback() != ESP_OK) {
            ESP_LOGE(kTag, "OTA confirm failed");
        } else {
            ESP_LOGI(kTag, "OTA image confirmed");
        }
    }
}

#if defined(CONFIG_NVS_ENCRYPTION) && CONFIG_NVS_ENCRYPTION
bool has_plaintext_credentials() noexcept {
    const esp_partition_t* part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, "nvs");
    if (part == nullptr) return false;
    constexpr char kPass[] = "wifi_pass";
    constexpr char kSsid[] = "wifi_ssid";
    constexpr size_t kNeedle = sizeof(kPass) - 1u;
    const size_t size = static_cast<size_t>(part->size);
    char buf[128];
    size_t carry = 0u;
    for (size_t off = 0u; off < size; ) {
        const size_t chunk = (size - off < (sizeof(buf) - carry)) ? (size - off) : (sizeof(buf) - carry);
        if (esp_partition_read(part, off, buf + carry, chunk) != ESP_OK) return false;
        const size_t total = carry + chunk;
        for (size_t i = 0u; i + kNeedle <= total; ++i) {
            if (std::memcmp(buf + i, kPass, kNeedle) == 0 ||
                std::memcmp(buf + i, kSsid, kNeedle) == 0) {
                return true;
            }
        }
        carry = (total < kNeedle - 1u) ? total : (kNeedle - 1u);
        std::memmove(buf, buf + total - carry, carry);
        off += chunk;
    }
    return false;
}
#endif

void nvs_boot() noexcept {
#if defined(CONFIG_NVS_ENCRYPTION) && CONFIG_NVS_ENCRYPTION
    if (has_plaintext_credentials()) {
        ESP_LOGW(kTag, "legacy plaintext NVS credentials found: erasing before encryption");
        (void)nvs_flash_erase();
    }
#endif
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        (void)nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) ESP_LOGE(kTag, "nvs init failed: %d", static_cast<int>(err));
}

} // namespace

extern "C" void app_main(void) {
    nvs_boot();
    board::init();
    (void)mcframe_c3_power_init();
    embed::c3::load_credentials();

    const auto& creds = embed::c3::current_credentials();
    g_net_cfg.ssid = creds.ssid;
    g_net_cfg.password = creds.password;
    g_ble_cfg.name = "MCFrame-C3";
    g_ble_cfg.auto_advertise = false;
    // Провижининг меняет Wi-Fi-креды: требуем pairing с отображением
    // случайного passkey в serial-консоли и разрешаем запись только в
    // защищённом соединении. Реклама при этом открывается лишь командой
    // `ble prov` на ограниченное время.
    g_ble_cfg.security = embed::hal::BleSecurity::Mitm;
    g_ble_cfg.passkey = 0u;
    embed::shell::set_init_status(Status::Unavailable, Status::Unavailable);

    g_ble_queue = xQueueCreateStatic(
        kBleQueueDepth, sizeof(BleWriteRequest),
        reinterpret_cast<uint8_t*>(g_ble_queue_buf), &g_ble_queue_storage);
    if (g_ble_queue == nullptr) {
        ESP_LOGE(kTag, "BLE provisioning queue init failed");
    }
    g_ble_task = xTaskCreateStatic(
        &ble_worker, "ble-wr",
        sizeof(g_ble_task_stack) / sizeof(g_ble_task_stack[0]),
        nullptr, 4u, g_ble_task_stack, &g_ble_task_storage);
    if (g_ble_task == nullptr) {
        ESP_LOGE(kTag, "BLE provisioning worker init failed");
    }
    (void)board::ble().on_write(&ble_write, nullptr);
    (void)board::ble().subscribe(&ble_event, nullptr);

    const bool wifi_ok = try_wifi_init();
    const bool ble_ok = try_ble_init();
    if (!wifi_ok) {
        char line[128]{};
        (void)std::snprintf(line, sizeof(line),
                            "wifi: init failed: %s (retrying; see 'status')\n",
                            embed::shell::status_name(g_wifi_status));
        console_write_line(line);
    }
    if (!ble_ok) {
        char line[128]{};
        (void)std::snprintf(line, sizeof(line),
                            "ble: init failed: %s (retrying; see 'status')\n",
                            embed::shell::status_name(g_ble_status));
        console_write_line(line);
    }
    print_onboarding_if_needed();

    g_shell.init(&shell_write, nullptr);
    board_shell::add_board_commands(g_shell);
    g_shell.prompt();

    const embed::Status st = g_shell_task.init(
        &shell_task, nullptr, "shell", g_shell_stack,
        sizeof(g_shell_stack) / sizeof(g_shell_stack[0]), 0u);
    if (st == embed::Status::Ok) {
        (void)mcframe_c3_watchdog_add(g_shell_task.handle());
    } else {
        ESP_LOGE(kTag, "shell task init failed: %d", static_cast<int>(st));
        (void)esp_ota_mark_app_invalid_rollback_and_reboot();
    }
    confirm_ota();
    ESP_LOGI(kTag, "MCFrame C3 ready");
}
