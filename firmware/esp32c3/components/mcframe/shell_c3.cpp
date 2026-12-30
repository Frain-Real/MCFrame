// ESP32-C3 builtins: help, reboot, WiFi provisioning, BLE control, HTTPS OTA.
#include "os/shell/shell.hpp"
#include "board.hpp"
#include "shell_c3.hpp"
#include "ota_https.hpp"
#include "wifi_credentials_c3.hpp"
#include "boards/esp32c3/provisioning.hpp"
#include "esp_system.h"
#include "esp_pm.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstring>

namespace embed::shell {
namespace {
using embed::hal::BleRole;
using embed::hal::BleScanResult;
using embed::hal::NetState;
using embed::hal::NetworkConfig;
using embed::hal::ScanResult;
using embed::c3::check_password;
using embed::c3::check_ssid;
using embed::c3::check_credentials;
using embed::c3::CredError;
using embed::c3::credential_error;
using embed::c3::current_credentials;
using embed::c3::kPasswordMax;
using embed::c3::kSsidMax;
using embed::c3::nvs_encryption_enabled;
using embed::c3::SaveResult;
using embed::c3::save_credentials;
using embed::c3::WifiCredentials;

void cmd_help(Console& c, const char*) noexcept { c.help(); }
void cmd_reboot(Console&, const char*) noexcept { esp_restart(); }

bool starts_with(const char* s, const char* p) noexcept {
    while (*p != '\0') { if (*s != *p) return false; ++s; ++p; }
    return true;
}

constexpr Size kScanMax = 16u;

enum class ScanState : uint8_t { Idle, Running, Done, Failed };

struct ScanShared {
    ScanResult results[kScanMax]{};
    Size count = 0u;
    Status status = Status::Ok;
    volatile ScanState state = ScanState::Idle;
    TaskHandle_t task = nullptr;
    StaticTask_t task_storage{};
    StackType_t stack[4096]{};
};

ScanShared g_scan;
bool g_drop_lf = false;

constexpr Size kOtaUrlMax = 256u;
constexpr Size kOtaErrorMax = 96u;
constexpr uint32_t kOtaTaskStack = 8192u;

enum class OtaState : uint8_t { Idle, Running, Done, Failed };

struct OtaShared {
    char url[kOtaUrlMax]{};
    char error[kOtaErrorMax]{};
    volatile uint32_t read_bytes = 0u;
    volatile uint32_t total_bytes = 0u;
    volatile OtaState state = OtaState::Idle;
    TaskHandle_t task = nullptr;
    StaticTask_t task_storage{};
    StackType_t stack[kOtaTaskStack]{};
};

OtaShared g_ota;

void ota_progress_cb(void* ctx, uint32_t read_bytes, uint32_t total_bytes) noexcept {
    auto* ota = static_cast<OtaShared*>(ctx);
    ota->read_bytes = read_bytes;
    ota->total_bytes = total_bytes;
}

void ota_error_cb(void* ctx, const char* message) noexcept {
    if (message == nullptr) message = "unknown error";
    auto* ota = static_cast<OtaShared*>(ctx);
    Size i = 0u;
    for (; i + 1u < kOtaErrorMax && message[i] != '\0'; ++i) ota->error[i] = message[i];
    ota->error[i] = '\0';
}

// OTA идёт в отдельной задаче, поэтому shell-задача продолжает обрабатывать
// ввод и кормить TWDT даже во время долгой загрузки. Сама OTA-задача в TWDT
// не подписывается: её сетевые вызовы бывают дольше тайм-аута watchdog.
void ota_worker(void* /*ctx*/) noexcept {
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        const bool ok = mcframe_c3_ota_https(g_ota.url, &ota_progress_cb, &ota_error_cb, &g_ota);
        __sync_synchronize();
        if (!ok) {
            g_ota.state = OtaState::Failed;
            continue;
        }
        g_ota.state = OtaState::Done;
        vTaskDelay(pdMS_TO_TICKS(1500));
        esp_restart();
    }
}

constexpr uint32_t kProvisionDefaultSeconds = 120u;
constexpr uint32_t kProvisionMaxSeconds = 600u;
embed::esp32c3::ProvisionWindow g_provision;
Status g_wifi_init = Status::Unavailable;
Status g_ble_init = Status::Unavailable;

const char* net_state_name(NetState st) noexcept {
    switch (st) {
        case NetState::Off: return "off";
        case NetState::Idle: return "idle";
        case NetState::Connecting: return "connecting";
        case NetState::Connected: return "connected";
        case NetState::Ap: return "ap";
        case NetState::Error: return "error";
    }
    return "unknown";
}

const char* window_close_name(embed::esp32c3::ProvisionWindow::CloseReason r) noexcept {
    using Reason = embed::esp32c3::ProvisionWindow::CloseReason;
    switch (r) {
        case Reason::None: return "never opened";
        case Reason::Applied: return "applied";
        case Reason::Expired: return "expired";
        case Reason::Closed: return "closed";
    }
    return "unknown";
}

uint32_t now_ms() noexcept {
    return static_cast<uint32_t>(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

void print_scan_result(Console& c, const ScanResult* results, Size count, Status status) noexcept {
    if (status != Status::Ok) {
        c.write("wifi: scan failed: ");
        c.write(status_name(status));
        c.write("\n");
        return;
    }
    if (count == 0u) {
        c.write("wifi: scan complete: no networks\n");
        return;
    }
    c.write("wifi: ");
    c.write_u32(count);
    c.write(" networks\n");
    for (Size i = 0u; i < count; ++i) {
        c.write("  ");
        c.write(results[i].ssid[0] != '\0' ? results[i].ssid : "(hidden)");
        c.write(" rssi=");
        const int32_t rssi = static_cast<int32_t>(results[i].rssi);
        if (rssi < 0) {
            c.write("-");
            c.write_u32(static_cast<uint32_t>(-rssi));
        } else {
            c.write_u32(static_cast<uint32_t>(rssi));
        }
        c.write(" ch=");
        c.write_u32(results[i].channel);
        c.write("\n");
    }
}

void scan_worker(void* /*arg*/) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        Size found = 0u;
        const Status st = board::wifi().scan(g_scan.results, kScanMax, found);
        g_scan.count = found > kScanMax ? kScanMax : found;
        g_scan.status = st;
        __sync_synchronize();
        g_scan.state = (st == Status::Ok) ? ScanState::Done : ScanState::Failed;
    }
}

bool ensure_scan_task() noexcept {
    if (g_scan.task != nullptr) return true;
    g_scan.task = xTaskCreateStatic(&scan_worker, "wifi-scan",
        sizeof(g_scan.stack) / sizeof(g_scan.stack[0]), nullptr, 2u,
        g_scan.stack, &g_scan.task_storage);
    return g_scan.task != nullptr;
}

void start_scan(Console& c) noexcept {
    if (g_scan.state == ScanState::Running) {
        c.write("wifi: scan already running\n");
        return;
    }
    if (!ensure_scan_task()) {
        c.write("wifi: scan failed: out of memory\n");
        return;
    }
    g_scan.count = 0u;
    g_scan.status = Status::Ok;
    g_scan.state = ScanState::Running;
    xTaskNotifyGive(g_scan.task);
    c.write("wifi: scanning...\n");
}

enum class LineResult : uint8_t { Ok, Cancelled, TooLong, IoError };

LineResult read_line(Console& c, char* out, Size cap, bool secret, const char* prompt) noexcept {
    Size len = 0u;
    Size esc = 0u;
    bool too_long = false;
    bool skip_lf = g_drop_lf;
    g_drop_lf = false;
    c.write(prompt);
    for (;;) {
        char ch = '\0';
        Size n = 0u;
        const Status st = board::console().read(&ch, 1u, n, 50u);
        (void)esp_task_wdt_reset();
        if (st == Status::Timeout) continue;
        if (st != Status::Ok || n != 1u) {
            g_drop_lf = false;
            c.write("\nwifi: console input failed\n");
            out[0] = '\0';
            return LineResult::IoError;
        }
        if (skip_lf) {
            skip_lf = false;
            if (ch == '\n') continue;
        }
        if (esc > 0u) { --esc; continue; }
        if (ch == 0x1B) { esc = 2u; continue; }
        if (ch == '\r' || ch == '\n') {
            if (ch == '\r') g_drop_lf = true;
            c.write("\n");
            out[len] = '\0';
            return too_long ? LineResult::TooLong : LineResult::Ok;
        }
        if (ch == 0x03) {
            g_drop_lf = false;
            c.write("^C\n");
            out[0] = '\0';
            return LineResult::Cancelled;
        }
        if (ch == '\b' || ch == 0x7F) {
            if (len > 0u) {
                --len;
                c.write("\b \b");
            }
            continue;
        }
        const unsigned char u = static_cast<unsigned char>(ch);
        if (u < 0x20u || u == 0x7Fu) continue;
        if (len >= cap) {
            too_long = true;
            continue;
        }
        out[len++] = ch;
        if (secret) {
            c.write("*");
        } else {
            const char echo[2] = {ch, '\0'};
            c.write(echo);
        }
    }
}

void apply_credentials(Console& c, const char* ssid, Size ssid_len,
                       const char* pass, Size pass_len) noexcept {
    const CredError err = check_credentials(ssid, ssid_len, pass, pass_len);
    if (err != CredError::Ok) {
        c.write("wifi: ");
        c.write(credential_error(err));
        c.write("\n");
        return;
    }

    WifiCredentials next = current_credentials();
    std::memcpy(next.ssid, ssid, ssid_len);
    next.ssid[ssid_len] = '\0';
    std::memcpy(next.password, pass, pass_len);
    next.password[pass_len] = '\0';
    NetworkConfig cfg{};
    cfg.ssid = next.ssid;
    cfg.password = next.password;
    const Status st = board::wifi().reconfigure(cfg);
    if (st != Status::Ok) {
        c.write("wifi: apply failed: ");
        c.write(status_name(st));
        c.write("\n");
        return;
    }
    current_credentials() = next;
    const SaveResult saved = save_credentials(next);
    if (saved == SaveResult::Ok) {
        c.write("wifi: credentials applied and saved");
        c.write(nvs_encryption_enabled() ? " (encrypted NVS)\n" : "\n");
    } else if (saved == SaveResult::PasswordNotPersisted) {
        c.write("wifi: credentials applied; password kept in RAM only (NVS encryption disabled)\n");
    } else if (saved == SaveResult::Invalid) {
        c.write("wifi: credentials applied but not saved: invalid\n");
    } else {
        c.write("wifi: credentials applied but NVS save failed\n");
    }
}

bool prompt_password_and_apply(Console& c, const char* ssid, Size ssid_len) noexcept {
    char pass[kPasswordMax + 1u]{};
    const LineResult pr = read_line(c, pass, kPasswordMax, true, "password: ");
    if (pr == LineResult::Cancelled) { c.write("wifi: cancelled\n"); return false; }
    if (pr == LineResult::TooLong) { c.write("wifi: password too long (max 64 bytes)\n"); return false; }
    if (pr != LineResult::Ok) return false;
    const Size pass_len = std::strlen(pass);
    const CredError pe = check_password(pass, pass_len);
    if (pe != CredError::Ok) {
        c.write("wifi: ");
        c.write(credential_error(pe));
        c.write("\n");
        std::memset(pass, 0, sizeof(pass));
        return false;
    }
    apply_credentials(c, ssid, ssid_len, pass, pass_len);
    std::memset(pass, 0, sizeof(pass));
    return true;
}

void prompt_wifi(Console& c) noexcept {
    char ssid[kSsidMax + 1u]{};
    const LineResult sr = read_line(c, ssid, kSsidMax, false, "ssid: ");
    if (sr == LineResult::Cancelled) { c.write("wifi: cancelled\n"); return; }
    if (sr == LineResult::TooLong) { c.write("wifi: SSID too long (max 32 bytes)\n"); return; }
    if (sr != LineResult::Ok) return;
    const Size ssid_len = std::strlen(ssid);
    const CredError se = check_ssid(ssid, ssid_len);
    if (se != CredError::Ok) {
        c.write("wifi: ");
        c.write(credential_error(se));
        c.write("\n");
        return;
    }
    (void)prompt_password_and_apply(c, ssid, ssid_len);
    std::memset(ssid, 0, sizeof(ssid));
}

void cmd_wifi(Console& c, const char* args) noexcept {
    while (args != nullptr && *args == ' ') ++args;
    if (args == nullptr || *args == '\0') {
        prompt_wifi(c);
        return;
    }
    if (starts_with(args, "scan") && (args[4] == '\0' || args[4] == ' ')) {
        start_scan(c);
        return;
    }
    for (const char* p = args; *p != '\0'; ++p) {
        if (*p == ' ') {
            c.write("wifi: password is not accepted on the command line\n"
                    "usage: wifi | wifi <ssid> | wifi scan\n");
            return;
        }
    }
    const Size ssid_len = std::strlen(args);
    const CredError se = check_ssid(args, ssid_len);
    if (se != CredError::Ok) {
        c.write("wifi: ");
        c.write(credential_error(se));
        c.write("\n");
        return;
    }
    (void)prompt_password_and_apply(c, args, ssid_len);
}

void scan_cb(void* ctx, const BleScanResult& r) noexcept {
    auto* c = static_cast<Console*>(ctx);
    if (c == nullptr) return;
    c->write("ble: ");
    c->write(r.name[0] != '\0' ? r.name : "(no name)");
    c->write(" rssi=");
    c->write_u32(static_cast<uint32_t>(static_cast<int32_t>(r.rssi)));
    c->write("\n");
}

void cmd_ble(Console& c, const char* args) noexcept {
    if (args == nullptr || *args == '\0') {
        c.write("ble: init=");
        c.write(status_name(g_ble_init));
        c.write(" caps=");
        c.write_hex(board::ble().caps());
        c.write("\nble: provisioning=");
        if (provisioning_window_open()) {
            const uint32_t rem = g_provision.remaining_ms(now_ms());
            c.write("open");
            if (rem > 0u) {
                c.write(" ");
                c.write_u32((rem + 999u) / 1000u);
                c.write("s left");
            }
            c.write("\n");
        } else {
            c.write("closed (");
            c.write(window_close_name(g_provision.last_close()));
            c.write(")\n");
        }
        c.write("ble: status=");
        c.write(board::ble().provisioning_status());
        c.write("\n");
        c.write("usage: ble scan | ble adv | ble stop | ble prov [seconds]\n");
        return;
    }
    if (starts_with(args, "scan")) {
        (void)board::ble().set_role(BleRole::Observer);
        const Status st = board::ble().scan_start(&scan_cb, &c);
        if (st == Status::Ok) {
            c.write("ble: scanning\n");
        } else {
            c.write("ble: scan failed: ");
            c.write(status_name(st));
            c.write("\n");
        }
    } else if (starts_with(args, "adv")) {
        const Status st = board::ble().set_role(BleRole::Peripheral);
        if (st == Status::Ok) {
            c.write("ble: advertising\n");
        } else {
            c.write("ble: advertising failed: ");
            c.write(status_name(st));
            c.write("\n");
        }
    } else if (starts_with(args, "stop")) {
        (void)board::ble().scan_stop();
        if (g_provision.close()) (void)board::ble().set_provisioning(false);
        (void)board::ble().stop_advertise();
        c.write("ble: stopped\n");
    } else if (starts_with(args, "prov") &&
               (args[4] == '\0' || args[4] == ' ')) {
        uint32_t seconds = 0u;
        const char* p = args + 4;
        while (*p == ' ') ++p;
        if (*p != '\0') {
            bool valid = true;
            while (*p != '\0') {
                if (*p < '0' || *p > '9' || seconds > 100000u) {
                    valid = false;
                    break;
                }
                seconds = seconds * 10u + static_cast<uint32_t>(*p - '0');
                ++p;
            }
            if (!valid || seconds == 0u) {
                c.write("ble: usage: ble prov [1..600]\n");
                return;
            }
            if (seconds > kProvisionMaxSeconds) {
                c.write("ble: provisioning window max 600 seconds\n");
                return;
            }
        }
        const uint32_t window = seconds == 0u ? kProvisionDefaultSeconds : seconds;
        if (!provisioning_open(window)) {
            c.write("ble: provisioning unavailable: ");
            c.write(g_ble_init != Status::Ok ? status_name(g_ble_init) : "window error");
            c.write("\n");
            return;
        }
        c.write("ble: provisioning open for ");
        c.write_u32(window);
        c.write(" s; write SSID/password via BLE, window closes after apply\n");
    } else {
        c.write("usage: ble scan | ble adv | ble stop | ble prov [seconds]\n");
    }
}

void cmd_status(Console& c, const char*) noexcept {
    c.write("wifi: init=");
    c.write(status_name(g_wifi_init));
    c.write(" state=");
    c.write(net_state_name(board::wifi().state()));
    c.write(" ap=");
    c.write(board::wifi().ap_running() ? "running\n" : "stopped\n");
    c.write("ble: init=");
    c.write(status_name(g_ble_init));
    c.write(" adv=");
    c.write(board::ble().advertising() ? "on" : "off");
    c.write(" provisioning=");
    if (provisioning_window_open()) {
        const uint32_t rem = g_provision.remaining_ms(now_ms());
        c.write("open");
        if (rem > 0u) {
            c.write(" ");
            c.write_u32((rem + 999u) / 1000u);
            c.write("s left");
        }
    } else {
        c.write("closed (");
        c.write(window_close_name(g_provision.last_close()));
        c.write(")");
    }
    c.write("\nble: status=");
    c.write(board::ble().provisioning_status());
    c.write("\nonboarding: run 'wifi' (serial) or 'ble prov 120' (BLE), then write SSID/password\n");
}

void cmd_heap(Console& c, const char*) noexcept {
    c.write("heap: free=");
    c.write_u32(esp_get_free_heap_size());
    c.write(" min=");
    c.write_u32(esp_get_minimum_free_heap_size());
    c.write("\n");
}

void cmd_tasks(Console& c, const char*) noexcept {
    TaskStatus_t st[24]{};
    const UBaseType_t n = uxTaskGetSystemState(st, 24u, nullptr);
    for (UBaseType_t i = 0u; i < n; ++i) {
        c.write(st[i].pcTaskName != nullptr ? st[i].pcTaskName : "?");
        c.write(" prio=");
        c.write_u32(st[i].uxCurrentPriority);
        c.write(" stack_free=");
        c.write_u32(st[i].usStackHighWaterMark);
        c.write("\n");
    }
}

void cmd_reset(Console& c, const char*) noexcept {
    c.write("reset reason: ");
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON: c.write("power-on"); break;
        case ESP_RST_SW: c.write("software"); break;
        case ESP_RST_PANIC: c.write("panic"); break;
        case ESP_RST_INT_WDT: c.write("interrupt-wdt"); break;
        case ESP_RST_TASK_WDT: c.write("task-wdt"); break;
        case ESP_RST_BROWNOUT: c.write("brownout"); break;
        default: c.write("other"); break;
    }
    c.write("\n");
}

void cmd_power(Console& c, const char*) noexcept {
    esp_pm_config_t cfg{};
    if (esp_pm_get_configuration(&cfg) == ESP_OK) {
        c.write("power: max=");
        c.write_u32(static_cast<uint32_t>(cfg.max_freq_mhz));
        c.write(" min=");
        c.write_u32(static_cast<uint32_t>(cfg.min_freq_mhz));
        c.write(" light_sleep=");
        c.write(cfg.light_sleep_enable ? "on\n" : "off\n");
    } else {
        c.write("power: PM disabled\n");
    }
}

void cmd_ota(Console& c, const char* args) noexcept {
    if (args == nullptr || *args == '\0') { c.write("usage: ota <https-url>\n"); return; }
    if (!starts_with(args, "https://")) { c.write("ota: url must start with https://\n"); return; }
    const Size len = std::strlen(args);
    if (len >= kOtaUrlMax) { c.write("ota: url too long\n"); return; }
    const OtaState st = g_ota.state;
    if (st == OtaState::Running || st == OtaState::Done) {
        c.write("ota: already in progress\n");
        return;
    }
    std::memcpy(g_ota.url, args, len + 1u);
    g_ota.read_bytes = 0u;
    g_ota.total_bytes = 0u;
    g_ota.error[0] = '\0';
    __sync_synchronize();
    g_ota.state = OtaState::Running;
    if (g_ota.task == nullptr) {
        g_ota.task = xTaskCreateStatic(ota_worker, "ota", kOtaTaskStack, nullptr, 3u,
                                       g_ota.stack, &g_ota.task_storage);
        if (g_ota.task == nullptr) {
            g_ota.state = OtaState::Idle;
            c.write("ota: cannot create task\n");
            return;
        }
    }
    (void)xTaskNotifyGive(g_ota.task);
    c.write("ota: started in background, progress below\n");
}

const Command kBuiltins[] = {
    {"help",   "list commands", &cmd_help},
    {"reboot", "restart ESP32-C3", &cmd_reboot},
    {"status", "wifi/ble/provisioning status", &cmd_status},
    {"wifi",   "wifi | wifi <ssid> | wifi scan (prompts)", &cmd_wifi},
    {"ble",    "ble scan|adv|stop|prov [sec]", &cmd_ble},
    {"ota",    "ota <https-url>", &cmd_ota},
    {"heap",   "free heap", &cmd_heap},
    {"tasks",  "task list", &cmd_tasks},
    {"reset",  "reset reason", &cmd_reset},
    {"power",  "power config", &cmd_power},
};

} // namespace

const char* status_name(Status st) noexcept {
    switch (st) {
        case Status::Ok: return "ok";
        case Status::InvalidArg: return "invalid argument";
        case Status::NoMemory: return "out of memory";
        case Status::Busy: return "busy";
        case Status::Timeout: return "timeout";
        case Status::NotFound: return "not found";
        case Status::AlreadyExists: return "already exists";
        case Status::PermissionDenied: return "permission denied";
        case Status::NotSupported: return "not supported";
        case Status::HardwareError: return "hardware error";
        case Status::Unavailable: return "unavailable";
        case Status::Fault: return "fault";
        case Status::Aborted: return "aborted";
        case Status::TimeNotSynced: return "time not synced";
        case Status::Overflow: return "overflow";
        case Status::Corruption: return "corruption";
    }
    return "unknown error";
}

void set_init_status(Status wifi, Status ble) noexcept {
    g_wifi_init = wifi;
    g_ble_init = ble;
}

Status wifi_init_status() noexcept { return g_wifi_init; }
Status ble_init_status() noexcept { return g_ble_init; }

void ota_poll(Console& c) noexcept {
    static OtaState reported = OtaState::Idle;
    static uint32_t reported_pct = 0u;
    static uint32_t reported_bytes = 0u;
    const OtaState st = g_ota.state;
    if (st == OtaState::Running) {
        if (reported != OtaState::Running) {
            reported = OtaState::Running;
            reported_pct = 0u;
            reported_bytes = 0u;
        }
        const uint32_t read = g_ota.read_bytes;
        const uint32_t total = g_ota.total_bytes;
        if (total > 0u) {
            uint32_t pct = static_cast<uint32_t>((static_cast<uint64_t>(read) * 100u) / total);
            if (pct > 100u) pct = 100u;
            if (pct >= reported_pct + 10u || (pct == 100u && reported_pct != 100u)) {
                c.write("ota: ");
                c.write_u32(pct);
                c.write("% (");
                c.write_u32(read >> 10);
                c.write("/");
                c.write_u32(total >> 10);
                c.write(" KiB)\n");
                reported_pct = pct;
            }
        } else if (read >= reported_bytes + 65536u) {
            c.write("ota: ");
            c.write_u32(read >> 10);
            c.write(" KiB downloaded\n");
            reported_bytes = read;
        }
        return;
    }
    if (st == reported) return;
    reported = st;
    if (st == OtaState::Failed) {
        __sync_synchronize();
        c.write("ota: failed");
        if (g_ota.error[0] != '\0') {
            c.write(": ");
            c.write(g_ota.error);
        }
        c.write("\n");
    } else if (st == OtaState::Done) {
        c.write("ota: image written; restarting...\n");
    }
}

bool drop_lf_after_cr(char c) noexcept {
    if (!g_drop_lf) return false;
    g_drop_lf = false;
    return c == '\n';
}

bool provisioning_open(uint32_t seconds) noexcept {
    if (seconds == 0u) seconds = kProvisionDefaultSeconds;
    if (seconds > kProvisionMaxSeconds) return false;
    const Status st = board::ble().set_provisioning(true);
    if (st != Status::Ok) return false;
    if (g_provision.open(now_ms(), seconds * 1000u) != Status::Ok) {
        (void)board::ble().set_provisioning(false);
        return false;
    }
    return true;
}

bool provisioning_expire(uint32_t ts_ms) noexcept {
    if (!g_provision.expire(ts_ms)) return false;
    (void)board::ble().set_provisioning(false);
    return true;
}

void provisioning_applied() noexcept {
    if (g_provision.on_applied()) {
        (void)board::ble().set_provisioning(false);
    }
}

bool provisioning_window_open() noexcept {
    return g_provision.is_open();
}

void wifi_scan_poll(Console& c) noexcept {
    const ScanState state = g_scan.state;
    if (state != ScanState::Done && state != ScanState::Failed) return;
    __sync_synchronize();
    g_scan.state = ScanState::Idle;
    c.write("\n");
    print_scan_result(c, g_scan.results, g_scan.count,
                      state == ScanState::Done ? Status::Ok : g_scan.status);
    c.prompt();
}

const Command* builtins(Size& count) noexcept {
    count = sizeof(kBuiltins) / sizeof(kBuiltins[0]);
    return kBuiltins;
}

} // namespace embed::shell
