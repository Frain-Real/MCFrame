// Компиляционная проверка реальной раскладки регистров stm32m4_min.h
// (без fake-заглушек). Один файл проверяет F4 и G4 по MCFRAME_SOC_STM32G4.
#include "stm32m4_min.h"

#include <cstddef>
#include <cstdio>

#if defined(MCFRAME_SOC_STM32G4)
static_assert(offsetof(SCB_Type, VTOR) == 0x08, "SCB VTOR");
static_assert(offsetof(RTC_TypeDef, TR) == 0x00, "RTC TR");
static_assert(offsetof(RTC_TypeDef, DR) == 0x04, "RTC DR");
static_assert(offsetof(RTC_TypeDef, SSR) == 0x08, "RTC SSR");
static_assert(offsetof(RTC_TypeDef, ICSR) == 0x0C, "RTC ICSR");
static_assert(offsetof(RTC_TypeDef, PRER) == 0x10, "RTC PRER");
static_assert(offsetof(RTC_TypeDef, WUTR) == 0x14, "RTC WUTR");
static_assert(offsetof(RTC_TypeDef, CR) == 0x18, "RTC CR");
static_assert(offsetof(RTC_TypeDef, WPR) == 0x24, "RTC WPR");
static_assert(offsetof(RTC_TypeDef, SR) == 0x50, "RTC SR");
static_assert(offsetof(RTC_TypeDef, SCR) == 0x5C, "RTC SCR");
static_assert(offsetof(TAMP_TypeDef, BKP) == 0x100, "TAMP BKP");
static_assert(offsetof(PWR_TypeDef, CR1) == 0x00, "PWR CR1");
static_assert(offsetof(PWR_TypeDef, CR2) == 0x04, "PWR CR2");
static_assert(offsetof(PWR_TypeDef, SR2) == 0x14, "PWR SR2");
static_assert(offsetof(RCC_TypeDef, PLLCFGR) == 0x0C, "RCC PLLCFGR");
static_assert(offsetof(RCC_TypeDef, APB1ENR1) == 0x58, "RCC APB1ENR1");
static_assert(offsetof(RCC_TypeDef, BDCR) == 0x90, "RCC BDCR");
static_assert(offsetof(FLASH_TypeDef, KEYR) == 0x08, "FLASH KEYR");
static_assert(offsetof(FLASH_TypeDef, SR) == 0x10, "FLASH SR");
static_assert(offsetof(FLASH_TypeDef, CR) == 0x14, "FLASH CR");
static_assert(MCFRAME_RCC_BDCR_ADDR == 0x40021090UL, "BDCR address G4");
static_assert(MCFRAME_RCC_CSR_ADDR == 0x40021094UL, "CSR address G4");
static_assert(RCC_CR_HSION == (1u << 8), "G4 HSION bit");
static_assert(RCC_CFGR_PPRE1 == (7u << 8), "G4 PPRE1");
#else
static_assert(offsetof(SCB_Type, VTOR) == 0x08, "SCB VTOR");
static_assert(offsetof(RTC_TypeDef, TR) == 0x00, "RTC TR");
static_assert(offsetof(RTC_TypeDef, DR) == 0x04, "RTC DR");
static_assert(offsetof(RTC_TypeDef, CR) == 0x08, "RTC CR");
static_assert(offsetof(RTC_TypeDef, ISR) == 0x0C, "RTC ISR");
static_assert(offsetof(RTC_TypeDef, PRER) == 0x10, "RTC PRER");
static_assert(offsetof(RTC_TypeDef, WUTR) == 0x14, "RTC WUTR");
static_assert(offsetof(RTC_TypeDef, BKP) == 0x50, "RTC BKP");
static_assert(offsetof(PWR_TypeDef, CR) == 0x00, "PWR CR");
static_assert(offsetof(PWR_TypeDef, CSR) == 0x04, "PWR CSR");
static_assert(offsetof(RCC_TypeDef, PLLCFGR) == 0x04, "RCC PLLCFGR");
static_assert(offsetof(RCC_TypeDef, APB1ENR) == 0x40, "RCC APB1ENR");
static_assert(offsetof(FLASH_TypeDef, KEYR) == 0x04, "FLASH KEYR");
static_assert(offsetof(FLASH_TypeDef, SR) == 0x0C, "FLASH SR");
static_assert(offsetof(FLASH_TypeDef, CR) == 0x10, "FLASH CR");
static_assert(MCFRAME_RCC_BDCR_ADDR == 0x40023870UL, "BDCR address F4");
static_assert(MCFRAME_RCC_CSR_ADDR == 0x40023874UL, "CSR address F4");
static_assert(RCC_CR_HSION == (1u << 0), "F4 HSION bit");
static_assert(RCC_CFGR_PPRE1 == (7u << 10), "F4 PPRE1");
#endif

int main() {
#if defined(MCFRAME_SOC_STM32G4)
    if (reinterpret_cast<uintptr_t>(RCC) != 0x40021000UL ||
        reinterpret_cast<uintptr_t>(TAMP) != 0x40002400UL) {
        (void)std::puts("FAIL: G4 base address");
        return 1;
    }
    (void)std::puts("stm32m4 G4 register layout: OK");
#else
    if (reinterpret_cast<uintptr_t>(RCC) != 0x40023800UL) {
        (void)std::puts("FAIL: F4 base address");
        return 1;
    }
    (void)std::puts("stm32m4 F4 register layout: OK");
#endif
    return 0;
}
