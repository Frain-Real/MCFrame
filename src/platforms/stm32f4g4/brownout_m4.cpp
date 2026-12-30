// PVD для STM32F4/G4 (порог и EXTI16). У F4 — PWR_CR/PWR_CSR, у G4 —
// PWR_CR2/PWR_SR2 с другим набором пороговых уровней.
#include "../../os/power/brownout.hpp"
#include "stm32m4_min.h"

namespace embed::power {
namespace {
Brownout* g_pvd = nullptr;
#if defined(MCFRAME_SOC_STM32G4)
constexpr uint32_t kPvde = PWR_CR2_PVDE;
constexpr uint32_t kPls  = PWR_CR2_PLS;
constexpr uint32_t kPvdo = PWR_SR2_PVDO;
uint32_t level_bits(uint32_t mv) noexcept {
    if (mv <= 2000u) return 0u;   // 2.0 V
    if (mv <= 2200u) return 1u;   // 2.2 V
    if (mv <= 2400u) return 2u;   // 2.4 V
    if (mv <= 2500u) return 3u;   // 2.5 V
    if (mv <= 2600u) return 4u;   // 2.6 V
    if (mv <= 2800u) return 5u;   // 2.8 V
    return 6u;                    // 2.9 V (7 = external PVD_IN)
}
uint32_t level_mv(uint32_t b) noexcept {
    static constexpr uint32_t table[7] = {2000u, 2200u, 2400u, 2500u, 2600u, 2800u, 2900u};
    return b < 7u ? table[b] : 2900u;
}
#else
constexpr uint32_t kPvde = 1u << 4;
constexpr uint32_t kPls  = 0x7u << 5;
constexpr uint32_t kPvdo = 1u << 2;
uint32_t level_bits(uint32_t mv) noexcept {
    if (mv <= 2250u) return 0u;
    if (mv <= 2350u) return 1u;
    if (mv <= 2450u) return 2u;
    if (mv <= 2550u) return 3u;
    if (mv <= 2650u) return 4u;
    if (mv <= 2750u) return 5u;
    if (mv <= 2850u) return 6u;
    return 7u;
}
uint32_t level_mv(uint32_t b) noexcept { return 2200u + b * 100u; }
#endif
} // namespace

Brownout& Brownout::instance() noexcept { static Brownout b; return b; }

Status Brownout::init(uint32_t threshold_mv, Callback cb, void* ctx) noexcept {
    if (threshold_mv == 0u) threshold_mv = 2900u;
    cb_ = cb; ctx_ = ctx; g_pvd = this;
    threshold_mv_ = level_mv(level_bits(threshold_mv));
    MCFRAME_RCC_APB1ENR |= 1u << 28;   // PWREN
#if defined(MCFRAME_SOC_STM32G4)
    PWR->CR2 = (PWR->CR2 & ~kPls) | (level_bits(threshold_mv) << 1) | kPvde;
#else
    PWR->CR = (PWR->CR & ~kPls) | (level_bits(threshold_mv) << 5) | kPvde;
#endif
    EXTI->IMR |= 1u << 16;
    EXTI->FTSR |= 1u << 16;
    EXTI->RTSR |= 1u << 16;
    EXTI->PR = 1u << 16;
    NVIC_EnableIRQ(PVD_IRQn);
    enabled_ = true;
    return Status::Ok;
}
void Brownout::deinit() noexcept {
#if defined(MCFRAME_SOC_STM32G4)
    PWR->CR2 &= ~kPvde;
#else
    PWR->CR &= ~kPvde;
#endif
    EXTI->IMR &= ~(1u << 16);
    NVIC_DisableIRQ(PVD_IRQn);
    enabled_ = false;
    if (g_pvd == this) g_pvd = nullptr;
}
bool Brownout::below() const noexcept {
#if defined(MCFRAME_SOC_STM32G4)
    return enabled_ && (PWR->SR2 & kPvdo) != 0u;
#else
    return enabled_ && (PWR->CSR & kPvdo) != 0u;
#endif
}
void Brownout::isr() noexcept { if (enabled_ && cb_ != nullptr) cb_(ctx_); }
} // namespace embed::power

extern "C" void PVD_IRQHandler(void) {
    EXTI->PR = 1u << 16;
    embed::power::Brownout::instance().isr();
}
