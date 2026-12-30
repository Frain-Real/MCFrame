// Minimal platform contract for the C3 image.
//
// MCFrame scheduler is not compiled on ESP32-C3: the board uses FreeRTOS.
// Shell/TLS headers still pull in common.hpp helpers (Lock, OsTimer), so the
// critical-section entry points must exist. Everything scheduler-specific is
// intentionally absent: C3 code must not use embedding::platform::ops() for
// task switching or MCFrame timers.
#include "os/iplatform.hpp"
#include "freertos/FreeRTOS.h"

namespace {

portMUX_TYPE g_critical_mux = portMUX_INITIALIZER_UNLOCKED;

uint32_t c3_critical_enter() noexcept {
    portENTER_CRITICAL(&g_critical_mux);
    return 0u;
}

void c3_critical_exit(uint32_t /*state*/) noexcept {
    portEXIT_CRITICAL(&g_critical_mux);
}

embed::platform::Ops make_ops() noexcept {
    embed::platform::Ops ops{};
    ops.critical_enter = c3_critical_enter;
    ops.critical_exit = c3_critical_exit;
    return ops;
}

} // namespace

namespace embed::platform {

const Ops& ops() OS_PLATFORM_FN {
    static const Ops kOps = ::make_ops();
    return kOps;
}

} // namespace embed::platform
