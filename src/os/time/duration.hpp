// Типобезопасное время: Duration хранит МИКРОСЕКУНДЫ и переводит их в мс/тики
// с округлением ВВЕРХ; период тика задаётся при переводе (OsTimer::TickMs()).
#pragma once

#include <cstdint>

namespace embed::chrono {

namespace detail {
constexpr uint64_t sat_add(uint64_t a, uint64_t b) noexcept {
    return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}
constexpr uint64_t sat_mul(uint64_t a, uint64_t b) noexcept {
    if (a == 0u || b == 0u) return 0u;
    return a > UINT64_MAX / b ? UINT64_MAX : a * b;
}
constexpr uint64_t ceil_div(uint64_t a, uint64_t b) noexcept {
    return a / b + (a % b != 0u ? 1u : 0u);
}
} // namespace detail

/// Интервал в микросекундах; арифметика насыщается на UINT64_MAX (is_infinite()).
class Duration {
public:
    constexpr Duration() noexcept : us_(0u) {}

    static constexpr Duration from_us(uint64_t us) noexcept {
        Duration d;
        d.us_ = us;
        return d;
    }
    static constexpr Duration from_ms(uint64_t ms) noexcept {
        Duration d;
        d.us_ = detail::sat_mul(ms, 1000u);
        return d;
    }
    static constexpr Duration from_seconds(uint64_t s) noexcept {
        Duration d;
        d.us_ = detail::sat_mul(s, 1000000u);
        return d;
    }
/// Интервал в тиках при заданном периоде тика.
    static constexpr Duration from_ticks(uint64_t ticks, uint32_t tick_ms) noexcept {
        Duration d;
        d.us_ = detail::sat_mul(detail::sat_mul(ticks, tick_ms), 1000u);
        return d;
    }

    constexpr uint64_t us() const noexcept { return us_; }
    constexpr uint64_t ms() const noexcept {
        return is_infinite() ? UINT64_MAX : us_ / 1000u;
    }
/// Миллисекунды с округлением вверх; для бесконечности — UINT64_MAX.
    constexpr uint64_t ms_ceil() const noexcept {
        return is_infinite() ? UINT64_MAX : detail::ceil_div(us_, 1000u);
    }

/// Тиков, чтобы проспать не меньше интервала; ноль остаётся нулём (yield).
    constexpr uint32_t ticks_ceil(uint32_t tick_ms) const noexcept {
        if (us_ == 0u) return 0u;
        const uint64_t tick_us = uint64_t(tick_ms == 0u ? 1u : tick_ms) * 1000u;
        const uint64_t ticks = detail::ceil_div(us_, tick_us);
        return ticks > 0xFFFFFFFFu ? 0xFFFFFFFFu : static_cast<uint32_t>(ticks);
    }

    constexpr bool is_zero() const noexcept { return us_ == 0u; }
    constexpr bool is_infinite() const noexcept { return us_ == UINT64_MAX; }

    constexpr Duration operator+(Duration other) const noexcept {
        return from_us(detail::sat_add(us_, other.us_));
    }
    constexpr Duration operator-(Duration other) const noexcept {
        return from_us(us_ > other.us_ ? us_ - other.us_ : 0u);
    }
    constexpr Duration& operator+=(Duration other) noexcept {
        us_ = detail::sat_add(us_, other.us_);
        return *this;
    }
    constexpr Duration operator*(uint64_t factor) const noexcept {
        return from_us(detail::sat_mul(us_, factor));
    }
    constexpr bool operator==(Duration other) const noexcept { return us_ == other.us_; }
    constexpr bool operator!=(Duration other) const noexcept { return us_ != other.us_; }
    constexpr bool operator<(Duration other) const noexcept { return us_ < other.us_; }
    constexpr bool operator<=(Duration other) const noexcept { return us_ <= other.us_; }
    constexpr bool operator>(Duration other) const noexcept { return us_ > other.us_; }
    constexpr bool operator>=(Duration other) const noexcept { return us_ >= other.us_; }

private:
    uint64_t us_ = 0u;
};

/// Абсолютная точка на монотонной шкале миллисекунд.
class TimePoint {
public:
    constexpr TimePoint() noexcept : ms_(0u) {}
    static constexpr TimePoint from_ms(uint64_t ms) noexcept {
        TimePoint t;
        t.ms_ = ms;
        return t;
    }

    constexpr uint64_t ms() const noexcept { return ms_; }
    constexpr bool is_zero() const noexcept { return ms_ == 0u; }

    constexpr TimePoint operator+(Duration d) const noexcept {
        return from_ms(detail::sat_add(ms_, d.ms_ceil()));
    }
    constexpr Duration operator-(TimePoint other) const noexcept {
        return Duration::from_ms(ms_ > other.ms_ ? ms_ - other.ms_ : 0u);
    }
    constexpr bool operator==(TimePoint other) const noexcept { return ms_ == other.ms_; }
    constexpr bool operator!=(TimePoint other) const noexcept { return ms_ != other.ms_; }
    constexpr bool operator<(TimePoint other) const noexcept { return ms_ < other.ms_; }
    constexpr bool operator<=(TimePoint other) const noexcept { return ms_ <= other.ms_; }
    constexpr bool operator>(TimePoint other) const noexcept { return ms_ > other.ms_; }
    constexpr bool operator>=(TimePoint other) const noexcept { return ms_ >= other.ms_; }

private:
    uint64_t ms_ = 0u;
};

constexpr Duration microseconds(uint64_t us) noexcept { return Duration::from_us(us); }
constexpr Duration milliseconds(uint64_t ms) noexcept { return Duration::from_ms(ms); }
constexpr Duration seconds(uint64_t s) noexcept { return Duration::from_seconds(s); }

} // namespace embed::chrono
