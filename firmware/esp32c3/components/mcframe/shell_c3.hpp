// ESP32-C3 shell helpers used by app_main's input loop.
#pragma once

#include "os/common.hpp"

namespace embed::shell {

class Console;

void wifi_scan_poll(Console& console) noexcept;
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
