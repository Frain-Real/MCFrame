// Регрессия G4: RTCv3/TAMP, PWR CR1/CR2, RCC PLLCFGR по G4-раскладке.
// Общий стенд и проверки — в stm32m4_regs_fake.hpp.
#define MCFRAME_M4_POWER_TEST_HARNESS 1
#include "stm32m4_regs_fake.hpp"

int main() {
    return embed::test::run_power_tests("stm32m4_power_g4");
}
