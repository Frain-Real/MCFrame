// PVD/brown-out: предупреждение о просадке питания до потери
// работоспособности. На STM32 — компаратор с выбираемым порогом; даёт время
// завершить запись во Flash, сбросить OTA-сессию и записать маркер.
// Колбэк вызывается из ISR: короткий, без блокировок.
#pragma once

#include "../common.hpp"

namespace embed::power {

class Brownout {
public:
    using Callback = void (*)(void* ctx) noexcept;

    static Brownout& instance() noexcept;

    /// threshold_mv округляется к аппаратному порогу; 0 — по умолчанию (~2.9 В).
    Status init(uint32_t threshold_mv, Callback cb = nullptr, void* ctx = nullptr) noexcept;
    void deinit() noexcept;

    /// Питание ниже порога прямо сейчас.
    bool below() const noexcept;
    bool enabled() const noexcept { return enabled_; }
    uint32_t threshold_mv() const noexcept { return threshold_mv_; }

    void isr() noexcept;

private:
    Brownout() noexcept = default;
    bool enabled_ = false;
    uint32_t threshold_mv_ = 0u;
    Callback cb_ = nullptr;
    void* ctx_ = nullptr;
};

} // namespace embed::power
