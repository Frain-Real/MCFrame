// ESP32-C3: HTTPS OTA with TLS (certificate bundle).
#include "ota_https.hpp"
#include "isrg_root_x1.hpp"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include <cstdio>
#include <cstddef>

namespace {
constexpr char kTag[] = "ota";

void report_error(OtaErrorCallback on_error, void* ctx, const char* stage, esp_err_t err) noexcept {
    if (on_error == nullptr) return;
    char message[80];
    std::snprintf(message, sizeof(message), "%s: %s", stage, esp_err_to_name(err));
    on_error(ctx, message);
}

void report_progress(esp_https_ota_handle_t handle, OtaProgressCallback on_progress, void* ctx) noexcept {
    if (on_progress == nullptr) return;
    int read = esp_https_ota_get_image_len_read(handle);
    int total = esp_https_ota_get_image_size(handle);
    if (read < 0) read = 0;
    if (total < 0) total = 0;
    on_progress(ctx, static_cast<uint32_t>(read), static_cast<uint32_t>(total));
}
}

extern "C" bool mcframe_c3_ota_https(const char* url, OtaProgressCallback on_progress,
                                     OtaErrorCallback on_error, void* ctx) {
    if (url == nullptr || url[0] == '\0') {
        if (on_error != nullptr) on_error(ctx, "invalid url");
        return false;
    }
    esp_http_client_config_t http{};
    http.url = url;
    http.cert_pem = kIsrgRootX1Pem;   // TLS: pin to ISRG Root X1
    http.timeout_ms = 15000;
    http.keep_alive_enable = true;

    esp_https_ota_config_t cfg{};
    cfg.http_config = &http;

    esp_https_ota_handle_t handle = nullptr;
    esp_err_t err = esp_https_ota_begin(&cfg, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "begin failed: %s", esp_err_to_name(err));
        report_error(on_error, ctx, "begin", err);
        return false;
    }
    for (;;) {
        err = esp_https_ota_perform(handle);
        report_progress(handle, on_progress, ctx);
        if (err != ESP_ERR_HTTPS_OTA_IN_PROGRESS) break;
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "perform failed: %s", esp_err_to_name(err));
        (void)esp_https_ota_abort(handle);
        report_error(on_error, ctx, "download", err);
        return false;
    }
    if (!esp_https_ota_is_complete_data_received(handle)) {
        (void)esp_https_ota_abort(handle);
        if (on_error != nullptr) on_error(ctx, "download incomplete");
        return false;
    }
    err = esp_https_ota_finish(handle);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "finish failed: %s", esp_err_to_name(err));
        report_error(on_error, ctx, "finish", err);
        return false;
    }
    ESP_LOGI(kTag, "OTA image accepted");
    return true;
}
