// ESP32-C3 shell helpers used by app_main's input loop.
#pragma once

#include "os/common.hpp"

namespace embed::shell {

class Console;

void wifi_scan_poll(Console& console) noexcept;
bool drop_lf_after_cr(char c) noexcept;

} // namespace embed::shell
