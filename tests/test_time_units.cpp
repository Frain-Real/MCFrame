// Duration/TimePoint: перевод единиц и округление вверх (сон не короче запрошенного).
#include "os/time/duration.hpp"
#include "os/core/task/sheduler.hpp"
#include "os/config/time_config.hpp"

#include <cstdio>

namespace {

int g_failed = 0;
int g_total = 0;

void check(const char* what, bool ok) {
    ++g_total;
    if (!ok) ++g_failed;
    std::printf("  [%s] %s\n", ok ? "OK  " : "FAIL", what);
}

using embed::chrono::Duration;
using embed::chrono::TimePoint;

void alarm_noop(void*) noexcept {}

static_assert(Duration::from_ms(10).ticks_ceil(10) == 1u, "10 мс при тике 10 мс — 1 тик");
static_assert(Duration::from_ms(11).ticks_ceil(10) == 2u, "11 мс округляется вверх до 2 тиков");
static_assert(Duration::from_ms(1).ticks_ceil(10) == 1u, "1 мс не должна стать нулём тиков");
static_assert(Duration::from_ms(0).ticks_ceil(10) == 0u, "0 мс — это yield, а не тик");
static_assert(Duration::from_ticks(3, 10).ms() == 30u, "3 тика по 10 мс — 30 мс");
static_assert(Duration::from_ms(1500).ms_ceil() == 1500u, "ms_ceil миллисекунд");
static_assert(Duration::from_us(1500).ms_ceil() == 2u, "1.5 мс округляется вверх до 2");
static_assert(TimePoint::from_ms(100).ms() == 100u, "TimePoint ms");
static_assert(Duration::from_ms(UINT64_MAX).us() == UINT64_MAX,
              "from_ms насыщается, а не переполняется");
static_assert(Duration::from_seconds(UINT64_MAX).us() == UINT64_MAX,
              "from_seconds насыщается");
static_assert(Duration::from_ticks(UINT64_MAX, 10u).us() == UINT64_MAX,
              "from_ticks насыщается");
static_assert(Duration::from_ticks(UINT64_MAX, 0xFFFFFFFFu).us() == UINT64_MAX,
              "from_ticks насыщается на обоих множителях");
static_assert(Duration::from_us(UINT64_MAX).ms_ceil() == UINT64_MAX,
              "ms_ceil бесконечности не превращается в ноль");
static_assert(Duration::from_us(UINT64_MAX - 1u).ms_ceil() != 0u,
              "ms_ceil у границы диапазона не переполняется");
static_assert(Duration::from_us(UINT64_MAX).ticks_ceil(10u) == 0xFFFFFFFFu,
              "ticks_ceil насыщается на uint32_t");
static_assert((Duration::from_us(UINT64_MAX) + Duration::from_us(1u)).is_infinite(),
              "сложение насыщается");
static_assert(TimePoint::from_ms(UINT64_MAX) + Duration::from_ms(1u)
                  == TimePoint::from_ms(UINT64_MAX),
              "TimePoint + Duration насыщается");
static_assert(TimePoint::from_ms(0u) + Duration::from_us(UINT64_MAX)
                  == TimePoint::from_ms(UINT64_MAX),
              "TimePoint + бесконечность насыщается");

}

int main() {
    std::printf("=== Duration / TimePoint ===\n");

    check("секунды в миллисекунды", embed::chrono::seconds(2).ms() == 2000u);
    check("миллисекунды в микросекунды", embed::chrono::milliseconds(2).us() == 2000u);
    check("сложение", (embed::chrono::milliseconds(200) + embed::chrono::milliseconds(300)).ms() == 500u);
    check("вычитание без отрицательных", (embed::chrono::milliseconds(100) - embed::chrono::milliseconds(300)).is_zero());
    check("умножение", (embed::chrono::milliseconds(10) * 5u).ms() == 50u);
    check("сравнение", embed::chrono::milliseconds(100) < embed::chrono::milliseconds(200));

    const TimePoint t0 = TimePoint::from_ms(1000u);
    const TimePoint t1 = t0 + embed::chrono::milliseconds(250u);
    check("TimePoint + Duration", t1.ms() == 1250u);
    check("TimePoint - TimePoint", (t1 - t0).ms() == 250u);
    check("отрицательная разница — ноль", (t0 - t1).is_zero());
    check("порядок TimePoint", t0 < t1);

    // Большие значения не заворачиваются в ноль; арифметика насыщается на UINT64_MAX.
    const Duration huge = Duration::from_us(UINT64_MAX);
    check("бесконечный Duration распознан", huge.is_infinite());
    check("ms_ceil бесконечности == UINT64_MAX", huge.ms_ceil() == UINT64_MAX);
    check("ms бесконечности == UINT64_MAX", huge.ms() == UINT64_MAX);
    check("ticks_ceil бесконечности насыщен",
          huge.ticks_ceil(10u) == 0xFFFFFFFFu);
    const Duration near = Duration::from_ms(UINT64_MAX / 2000u);
    check("умножение на 1000 насыщается",
          Duration::from_ms(UINT64_MAX).is_infinite());
    const Duration half = Duration::from_us(UINT64_MAX / 2u + 10u);
    Duration sum = half + half;
    check("сложение Duration насыщается", sum.is_infinite());
    sum = Duration::from_seconds(UINT64_MAX / 2000000u);
    check("умножение Duration насыщается", (sum * 3u).is_infinite());
    sum += near;
    sum += near;
    check("operator+= насыщается", sum.is_infinite());
    check("TimePoint + большой Duration насыщается",
          (TimePoint::from_ms(UINT64_MAX - 5u) + Duration::from_ms(10u)).ms()
              == UINT64_MAX);
    check("sleep_for-совместимый ms_ceil не ноль",
          Duration::from_us(UINT64_MAX).ms_ceil() != 0u);

    check("тик по умолчанию не ноль", embed::scheduler::tick_ms() != 0u);

    // SetAlarm обязан проверять результат UpdateTickLocked: если платформа
    // не поддерживает требуемый тик (здесь 70000 мс > 60000 мс), вызов
    // возвращает Unavailable и не занимает слот будильника.
    {
        using Timer = embed::config::OsTimer;
        Timer::Config cfg{};
        cfg.min_tick_ms = 1u;
        cfg.max_tick_ms = 70000u;
        cfg.default_tick_ms = 10u;
        cfg.alarm_tick_ms = 70000u;
        cfg.start_time_valid = true;
        check("OsTimer::Init(max_tick=70000)", Timer::Init(cfg) == embed::Status::Ok);
        const embed::DateTime at{2030u, 1u, 1u, 0u, 0u, 0u};
        const char* names[3] = {
            "SetAlarm с недоступным тиком -> Unavailable (1)",
            "SetAlarm с недоступным тиком -> Unavailable (2)",
            "SetAlarm с недоступным тиком -> Unavailable (3)"
        };
        for (unsigned i = 0u; i < 3u; ++i) {
            Timer::AlarmHandle h{};
            const embed::Status st = Timer::SetAlarm(at, embed::Repeat::Once,
                                                     &alarm_noop, nullptr, h);
            check(names[i], st == embed::Status::Unavailable);
            check("неудачный SetAlarm не выдаёт handle",
                  h.index == 0xFFu && h.gen == 0u);
            check("неудачный SetAlarm не занимает слот",
                  Timer::CancelAlarm(h) == embed::Status::InvalidArg);
        }
    }

    std::printf("%d/%d проверок пройдено%s\n", g_total - g_failed, g_total,
                g_failed == 0 ? " — все тесты пройдены" : " — ЕСТЬ ОШИБКИ");
    return g_failed == 0 ? 0 : 1;
}
