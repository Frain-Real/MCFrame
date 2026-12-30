// Компиляционная проверка реальной раскладки регистров stm32m4_min.h
// (без fake-заглушек). Один файл проверяет F4 и G4 по MCFRAME_SOC_STM32G4.
#include "stm32m4_min.h"
#include "stm32_periph_m4.hpp"
#include "dma_map_m4.hpp"

// Хелперы доступа к USART должны компилироваться для обеих карт.
[[maybe_unused]] int usart_helpers_compile_check(USART_TypeDef* u) noexcept {
    embed::stm32::usart_write_data(u, 0x55u);
    return static_cast<int>(embed::stm32::usart_status(u) |
                            embed::stm32::usart_read_data(u));
}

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
static_assert(offsetof(EXTI_TypeDef, RTSR1) == 0x08, "G4 EXTI RTSR1");
static_assert(offsetof(EXTI_TypeDef, PR1) == 0x14, "G4 EXTI PR1");
static_assert(offsetof(EXTI_TypeDef, IMR2) == 0x20, "G4 EXTI IMR2");
static_assert(offsetof(SYSCFG_TypeDef, EXTICR) == 0x08, "G4 SYSCFG EXTICR");
static_assert(RCC_APB2ENR_SYSCFGEN == (1u << 0), "G4 SYSCFGEN bit");
static_assert(RCC_APB2ENR_USART1EN == (1u << 14), "G4 USART1EN bit");
static_assert(RCC_AHB2ENR_GPIOAEN == (1u << 0), "G4 GPIOAEN AHB2 bit");
static_assert(RCC_AHB2ENR_GPIOBEN == (1u << 1), "G4 GPIOBEN AHB2 bit");
static_assert(RCC_AHB2ENR_GPIOCEN == (1u << 2), "G4 GPIOCEN AHB2 bit");
static_assert(RCC_AHB2ENR_GPIODEN == (1u << 3), "G4 GPIODEN AHB2 bit");
static_assert(RCC_AHB2ENR_GPIOEEN == (1u << 4), "G4 GPIOEEN AHB2 bit");
static_assert(embed::stm32::kGpioOnAhb2, "G4 GPIO clocked through AHB2ENR");
static_assert(offsetof(USART_TypeDef, CR1) == 0x00, "G4 USART CR1");
static_assert(offsetof(USART_TypeDef, CR2) == 0x04, "G4 USART CR2");
static_assert(offsetof(USART_TypeDef, CR3) == 0x08, "G4 USART CR3");
static_assert(offsetof(USART_TypeDef, BRR) == 0x0C, "G4 USART BRR");
static_assert(offsetof(USART_TypeDef, GTPR) == 0x10, "G4 USART GTPR");
static_assert(offsetof(USART_TypeDef, RTOR) == 0x14, "G4 USART RTOR");
static_assert(offsetof(USART_TypeDef, RQR) == 0x18, "G4 USART RQR");
static_assert(offsetof(USART_TypeDef, ISR) == 0x1C, "G4 USART ISR");
static_assert(offsetof(USART_TypeDef, ICR) == 0x20, "G4 USART ICR");
static_assert(offsetof(USART_TypeDef, RDR) == 0x24, "G4 USART RDR");
static_assert(offsetof(USART_TypeDef, TDR) == 0x28, "G4 USART TDR");
static_assert(offsetof(USART_TypeDef, PRESC) == 0x2C, "G4 USART PRESC");
static_assert(sizeof(USART_TypeDef) == 0x30, "G4 USART size");
static_assert(USART_CR1_UE == (1u << 0), "G4 UE bit 0");
static_assert(offsetof(ADC_TypeDef, ISR) == 0x00, "G4 ADC ISR");
static_assert(offsetof(ADC_TypeDef, IER) == 0x04, "G4 ADC IER");
static_assert(offsetof(ADC_TypeDef, CR) == 0x08, "G4 ADC CR");
static_assert(offsetof(ADC_TypeDef, CFGR) == 0x0C, "G4 ADC CFGR");
static_assert(offsetof(ADC_TypeDef, CFGR2) == 0x10, "G4 ADC CFGR2");
static_assert(offsetof(ADC_TypeDef, SMPR1) == 0x14, "G4 ADC SMPR1");
static_assert(offsetof(ADC_TypeDef, SMPR2) == 0x18, "G4 ADC SMPR2");
static_assert(offsetof(ADC_TypeDef, TR1) == 0x20, "G4 ADC TR1");
static_assert(offsetof(ADC_TypeDef, TR3) == 0x28, "G4 ADC TR3");
static_assert(offsetof(ADC_TypeDef, SQR1) == 0x30, "G4 ADC SQR1");
static_assert(offsetof(ADC_TypeDef, SQR4) == 0x3C, "G4 ADC SQR4");
static_assert(offsetof(ADC_TypeDef, DR) == 0x40, "G4 ADC DR");
static_assert(ADC_ISR_EOC == (1u << 2), "G4 ADC EOC bit 2");
static_assert(ADC_CR_ADVREGEN == (1u << 28), "G4 ADVREGEN bit 28");
static_assert(ADC_CR_ADSTART == (1u << 2), "G4 ADSTART bit 2");
static_assert(ADC_CFGR_RES == (3u << 3), "G4 CFGR RES bits 3:2");
static_assert(ADC_SQR1_SQ1 == (0x1Fu << 6), "G4 SQR1 SQ1 at bit 6");
// G4 DMAMUX1 request numbers (RM0440).
static_assert(embed::stm32::dma::route(embed::stm32::dma::Request::Spi1Rx).request == 10u,
              "G4 SPI1_RX request 10");
static_assert(embed::stm32::dma::route(embed::stm32::dma::Request::Spi1Tx).request == 11u,
              "G4 SPI1_TX request 11");
static_assert(embed::stm32::dma::route(embed::stm32::dma::Request::Spi2Rx).request == 12u,
              "G4 SPI2_RX request 12");
static_assert(embed::stm32::dma::route(embed::stm32::dma::Request::Spi2Tx).request == 13u,
              "G4 SPI2_TX request 13");
static_assert(embed::stm32::dma::route(embed::stm32::dma::Request::Usart1Rx).request == 24u,
              "G4 USART1_RX request 24");
static_assert(embed::stm32::dma::route(embed::stm32::dma::Request::Usart1Tx).request == 25u,
              "G4 USART1_TX request 25");
static_assert(embed::stm32::dma::route(embed::stm32::dma::Request::Usart2Rx).request == 26u,
              "G4 USART2_RX request 26");
static_assert(embed::stm32::dma::route(embed::stm32::dma::Request::Usart2Tx).request == 27u,
              "G4 USART2_TX request 27");
static_assert(embed::stm32::dma::route(embed::stm32::dma::Request::I2c1Rx).request == 16u,
              "G4 I2C1_RX request 16");
static_assert(embed::stm32::dma::route(embed::stm32::dma::Request::I2c1Tx).request == 17u,
              "G4 I2C1_TX request 17");
static_assert(embed::stm32::dma::route(embed::stm32::dma::Request::I2c2Rx).request == 18u,
              "G4 I2C2_RX request 18");
static_assert(embed::stm32::dma::route(embed::stm32::dma::Request::I2c2Tx).request == 19u,
              "G4 I2C2_TX request 19");
static_assert(embed::stm32::dma::route(embed::stm32::dma::Request::Adc1).request == 5u,
              "G4 ADC1 request 5");
static_assert(embed::stm32::dma::route(embed::stm32::dma::Request::Spi1Rx).controller == 1u,
              "G4 uses DMA1");
static_assert(offsetof(RNG_TypeDef, CR) == 0x00, "G4 RNG CR");
static_assert(offsetof(RNG_TypeDef, SR) == 0x04, "G4 RNG SR");
static_assert(offsetof(RNG_TypeDef, DR) == 0x08, "G4 RNG DR");
static_assert(RCC_AHB2ENR_RNGEN == (1u << 26), "G4 RNGEN bit 26");
static_assert(RNG_CR_RNGEN == (1u << 2), "RNG RNGEN bit 2");
static_assert(RTC_WAKEUP_EXTI_LINE == 20u, "G4 RTC wakeup EXTI line 20");
static_assert(RCC_CSR_LPWRRSTF == (1u << 31), "G4 LPWRRSTF bit 31");
static_assert(RCC_CSR_RMVF == (1u << 23), "G4 RMVF bit 23");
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
static_assert(offsetof(EXTI_TypeDef, RTSR) == 0x08, "F4 EXTI RTSR");
static_assert(offsetof(SYSCFG_TypeDef, EXTICR) == 0x08, "F4 SYSCFG EXTICR");
static_assert(RCC_APB2ENR_SYSCFGEN == (1u << 14), "F4 SYSCFGEN bit");
static_assert(RCC_APB2ENR_USART1EN == (1u << 4), "F4 USART1EN bit");
static_assert(!embed::stm32::kGpioOnAhb2, "F4 GPIO clocked through AHB1ENR");
static_assert(offsetof(USART_TypeDef, SR) == 0x00, "F4 USART SR");
static_assert(offsetof(USART_TypeDef, DR) == 0x04, "F4 USART DR");
static_assert(offsetof(USART_TypeDef, BRR) == 0x08, "F4 USART BRR");
static_assert(offsetof(USART_TypeDef, CR1) == 0x0C, "F4 USART CR1");
static_assert(offsetof(USART_TypeDef, CR2) == 0x10, "F4 USART CR2");
static_assert(offsetof(USART_TypeDef, CR3) == 0x14, "F4 USART CR3");
static_assert(offsetof(USART_TypeDef, GTPR) == 0x18, "F4 USART GTPR");
static_assert(sizeof(USART_TypeDef) == 0x1C, "F4 USART size");
static_assert(USART_CR1_UE == (1u << 13), "F4 UE bit 13");
static_assert(offsetof(ADC_TypeDef, SR) == 0x00, "F4 ADC SR");
static_assert(offsetof(ADC_TypeDef, CR1) == 0x04, "F4 ADC CR1");
static_assert(offsetof(ADC_TypeDef, CR2) == 0x08, "F4 ADC CR2");
static_assert(offsetof(ADC_TypeDef, SMPR1) == 0x0C, "F4 ADC SMPR1");
static_assert(offsetof(ADC_TypeDef, SQR1) == 0x2C, "F4 ADC SQR1");
static_assert(offsetof(ADC_TypeDef, DR) == 0x4C, "F4 ADC DR");
static_assert(ADC_SR_EOC == (1u << 1), "F4 ADC EOC bit 1");
static_assert(offsetof(RNG_TypeDef, CR) == 0x00, "F4 RNG CR");
static_assert(offsetof(RNG_TypeDef, SR) == 0x04, "F4 RNG SR");
static_assert(offsetof(RNG_TypeDef, DR) == 0x08, "F4 RNG DR");
static_assert(RCC_AHB2ENR_RNGEN == (1u << 6), "F4 RNGEN bit 6");
static_assert(RTC_WAKEUP_EXTI_LINE == 22u, "F4 RTC wakeup EXTI line 22");
static_assert(RCC_CSR_LPWRRSTF == (1u << 31), "F4 LPWRRSTF bit 31");
static_assert(RCC_CSR_RMVF == (1u << 24), "F4 RMVF bit 24");
#endif

int main() {
#if defined(MCFRAME_SOC_STM32G4)
    if (reinterpret_cast<uintptr_t>(RCC) != 0x40021000UL ||
        reinterpret_cast<uintptr_t>(TAMP) != 0x40002400UL ||
        reinterpret_cast<uintptr_t>(EXTI) != 0x40010400UL ||
        reinterpret_cast<uintptr_t>(SYSCFG) != 0x40010000UL ||
        reinterpret_cast<uintptr_t>(GPIOA) != 0x48000000UL ||
        reinterpret_cast<uintptr_t>(GPIOC) != 0x48000800UL ||
        reinterpret_cast<uintptr_t>(GPIOD) != 0x48000C00UL ||
        reinterpret_cast<uintptr_t>(GPIOE) != 0x48001000UL ||
        reinterpret_cast<uintptr_t>(USART1) != 0x40013800UL ||
        reinterpret_cast<uintptr_t>(RNG) != 0x50060800UL) {
        (void)std::puts("FAIL: G4 base address");
        return 1;
    }
    (void)std::puts("stm32m4 G4 register layout: OK");
#else
    if (reinterpret_cast<uintptr_t>(RCC) != 0x40023800UL ||
        reinterpret_cast<uintptr_t>(EXTI) != 0x40013C00UL ||
        reinterpret_cast<uintptr_t>(SYSCFG) != 0x40013800UL ||
        reinterpret_cast<uintptr_t>(GPIOA) != 0x40020000UL ||
        reinterpret_cast<uintptr_t>(GPIOE) != 0x40021000UL ||
        reinterpret_cast<uintptr_t>(USART1) != 0x40011000UL ||
        reinterpret_cast<uintptr_t>(RNG) != 0x50060800UL) {
        (void)std::puts("FAIL: F4 base address");
        return 1;
    }
    (void)std::puts("stm32m4 F4 register layout: OK");
#endif
    return 0;
}
