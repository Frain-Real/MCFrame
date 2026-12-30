// ESP32-C3 shell helpers used by app_main's input loop.
#pragma once

#include "os/common.hpp"

namespace embed::shell {

class Console;

const char* status_name(Status st) noexcept;

/// Последний статус инициализации подсистем, чтобы команда `status`
/// могла показать причину недоступности сети/Provisioning.
void set_init_status(Status wifi, Status ble) noexcept;
Status wifi_init_status() noexcept;
Status ble_init_status() noexcept;

void wifi_scan_poll(Console& console) noexcept;
/// Напечатать прогресс/ошибку фоновой OTA-задачи из shell-цикла.
void ota_poll(Console& console) noexcept;
bool drop_lf_after_cr(char c) noexcept;

/// Окно BLE-провижининга: открывается только явной командой `ble prov`,
/// живёт ограниченное время и закрывается после успешного применения.
bool provisioning_open(uint32_t seconds) noexcept;
/// Закрыть окно по таймеру. Возвращает true, если оно только что истекло.
bool provisioning_expire(uint32_t now_ms) noexcept;
/// Закрыть окно после успешного применения учётных данных.
void provisioning_applied() noexcept;
bool provisioning_window_open() noexcept;

} // namespace embed::shell
