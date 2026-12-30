// platforms/stm32/boot_stm32.cpp
// Переход к образу прошивки: проверка вектора и передача управления.
#include "boot_stm32.hpp"
#include "stm32_regs.hpp"

namespace embed::stm32::boot {

namespace {

// Адрес начала Flash: образы лежат по абсолютным адресам.
constexpr uint32_t kFlashBase = FLASH_BASE;

// Границы SRAM у STM32F103RB.
constexpr uint32_t kRamBase = 0x20000000u;
constexpr uint32_t kRamEnd  = kRamBase + 20u * 1024u;

// Переход на обработчик сброса. naked-ассемблер: компилятор не знает, что
// после перехода стек и таблица векторов другие.
extern "C" __attribute__((naked, noreturn, used))
void embed_boot_launch(uint32_t reset_handler) noexcept {
    __asm volatile(
        "   bx r0        \n"   // R0 = адрес обработчика сброса (после снятия бита Thumb)
        "   b .          \n"   // недостижимо: если вернулись — некуда идти
    );
}

} // namespace

uint32_t image_base() noexcept {
    return SCB->VTOR;
}

bool image_plausible(uint32_t addr, uint32_t capacity) noexcept {
    if (capacity < 8u) return false;
    if (addr < kFlashBase) return false;

    const auto* words = reinterpret_cast<volatile const uint32_t*>(addr);
    const uint32_t sp    = words[0];
    const uint32_t reset = words[1];

    // SP в пределах SRAM и выровнен по 8 байт (ARM EABI: иначе ломается
    // выравнивание аппаратного кадра исключения).
    if (sp < kRamBase || sp > kRamEnd) return false;
    if ((sp & 0x7u) != 0u) return false;

    // Reset внутри образа и в режиме Thumb.
    if ((reset & 1u) == 0u) return false;
    const uint32_t fn = reset & ~1u;
    if (fn < addr || fn >= (addr + capacity)) return false;

    return true;
}

void relocate_vectors(uint32_t addr) noexcept {
    SCB->VTOR = addr;
    __DSB();
    __ISB();
}

bool jump(uint32_t addr) noexcept {
    if (!image_plausible(addr, 0x1000000u)) return false;

    const auto* image = reinterpret_cast<volatile const uint32_t*>(addr);
    const uint32_t sp    = image[0];
    const uint32_t reset = image[1];

    // Прерывания запрещены: иначе уйдут в таблицу покидаемого образа.
    __disable_irq();
    __DSB();
    __ISB();

    // Системный тик остановлен: его обработчик живёт в покидаемом образе.
    SysTick->CTRL = 0u;

    // Снимаем защёлкнутые прерывания: иначе сработают до готовности нового образа.
    for (uint32_t i = 0u; i < 8u; ++i) {
        NVIC->ICPR[i] = 0xFFFFFFFFu;
    }
    NVIC->ICER[0] = 0xFFFFFFFFu;
    NVIC->ICER[1] = 0xFFFFFFFFu;

    relocate_vectors(addr);

    // Стек — из образа (до этой строки стек ещё наш).
    __set_MSP(sp);

    // Приоритеты PendSV/SysTick новый образ настроит сам (platform_timer_init).
    embed_boot_launch(reset & ~1u);

    return true;
}

namespace {

uint32_t ops_image_base() OS_PLATFORM_FN { return image_base(); }
bool ops_image_plausible(uint32_t addr, uint32_t capacity) OS_PLATFORM_FN {
    return image_plausible(addr, capacity);
}
bool ops_jump(uint32_t addr) OS_PLATFORM_FN { return jump(addr); }
void ops_relocate(uint32_t addr) OS_PLATFORM_FN { relocate_vectors(addr); }

const platform::BootOps kBootOps{
    &ops_image_base,
    &ops_image_plausible,
    &ops_jump,
    &ops_relocate,
};

} // namespace

const platform::BootOps& ops() noexcept { return kBootOps; }

} // namespace embed::stm32::boot
