#pragma once

#include "../time/timer.hpp"
#include "os_config.hpp"

namespace embed::config {

// Ёмкости модуля времени: -DMCFRAME_TIMER_COUNT=n, -DMCFRAME_ALARM_COUNT=m.
    #ifndef MCFRAME_TIMER_COUNT
    #define MCFRAME_TIMER_COUNT 4u
    #endif
    #ifndef MCFRAME_ALARM_COUNT
    #define MCFRAME_ALARM_COUNT 2u
    #endif
    #ifndef MCFRAME_HOOK_COUNT
// Два хука заняты ядром (scheduler::tick_hook и power::Supervisor::tick_hook), третий — запас приложения.
    #define MCFRAME_HOOK_COUNT 3u
    #endif

    using OsTimer = TimerModule<
        MCFRAME_TIMER_COUNT,
        MCFRAME_ALARM_COUNT,
        MCFRAME_HOOK_COUNT
    >;

}
