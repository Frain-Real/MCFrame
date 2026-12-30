// os/net/net_rand.hpp
// Общий xid-генератор для DHCP (32 бита) и DNS (16 бит): xorshift32 с
// подмешиванием времени ОС и финализатором. Отдельное состояние на каждый
// шаблонный экземпляр, чтобы потоки DHCP и DNS не коррелировали.
#pragma once

#include "../common.hpp"
#include "../config/time_config.hpp"

#include <cstdint>

namespace embed::net {
namespace detail {

template <uint32_t InitialState>
class XidGenerator {
public:
    /// 32-битный xid (DHCP): ноль запрещён, заменяется на 1.
    static uint32_t next32() noexcept {
        const uint32_t v = next_raw();
        return (v == 0u) ? 1u : v;
    }

    /// 16-битный xid (DNS): сворачиваем старшую половину в младшую.
    static uint16_t next16() noexcept {
        const uint32_t v = next_raw();
        return static_cast<uint16_t>(v ^ (v >> 16u));
    }

private:
    static uint32_t next_raw() noexcept {
        uint32_t seed = 0x9E3779B9u;
        if (config::OsTimer::TimeAvailable()) {
            seed ^= static_cast<uint32_t>(config::OsTimer::NowMs());
        }
        Lock lock;
        uint32_t x = state_;
        x ^= x << 13u;
        x ^= x >> 17u;
        x ^= x << 5u;
        state_ = x;
        uint32_t v = x ^ seed;
        v ^= v >> 16u;
        v *= 0x7FEB352Du;
        v ^= v >> 15u;
        v *= 0x846CA68Bu;
        v ^= v >> 16u;
        return v;
    }

    inline static uint32_t state_ = InitialState;
};

} // namespace detail
} // namespace embed::net
