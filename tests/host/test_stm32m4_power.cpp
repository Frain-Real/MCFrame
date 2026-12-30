// Регрессия deep sleep F4/G4: RTC wakeup 1 Гц (WUCKSEL) -> EXTI22 -> NVIC,
// снимается после STOP. Общий стенд и проверки — в stm32m4_regs_fake.hpp.
#define MCFRAME_M4_POWER_TEST_HARNESS 1
#include "stm32m4_regs_fake.hpp"

int main() {
    return embed::test::run_power_tests("stm32m4_power");
}
