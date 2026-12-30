// platforms/stm32/stm32_regs.hpp
#pragma once
// Единая точка доступа к регистрам: драйверы включают этот файл, а не CMSIS,
// чтобы один автомат драйвера собирался для МКУ и хостовых тестов.
// MCFRAME_STM32_REGS_FAKE подменяет указатели на программную модель с теми же
// именами регистров/масками/IRQ. Ветвление «для теста» есть только здесь.

#if defined(MCFRAME_STM32_REGS_FAKE)
#include "stm32_regs_fake.hpp"
#else
#include "stm32f10x.h"
#include "core_cm3.h"
#endif
