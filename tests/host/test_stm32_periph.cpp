#include "stm32_periph.hpp"
#include "boards/f103_generic/pins.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

namespace embed::stm32 {
Status exti_attach(GPIO_TypeDef*, uint8_t, hal::GpioEdge,
                   hal::GpioIrqCallback, void*) noexcept {
    return Status::NotSupported;
}
void exti_detach(uint8_t) noexcept {}
}

namespace {
int g_failed = 0;
int g_total = 0;
void check(const char* what, bool ok) {
    ++g_total;
    if (!ok) ++g_failed;
    (void)std::printf("  [%s] %s\n", ok ? "OK  " : "FAIL", what);
}

std::string readFile(const char* relative) {
    std::ifstream f(std::string(MCFRAME_SOURCE_DIR) + "/" + relative);
    return std::string(std::istreambuf_iterator<char>(f),
                       std::istreambuf_iterator<char>());
}
}

int main() {
    (void)std::puts("=== STM32F1 GPIO/SPI/PWM register test ===");
    using namespace embed;
    using namespace embed::stm32;

    GpioPin led{GPIOA, 5u};
    hal::GpioConfig out{};
    out.mode = hal::GpioMode::Output;
    out.initial = true;
    check("GPIO configure", led.configure(out) == Status::Ok);
    led.set(true);
    check("GPIO set BSRR", (GPIOA->BSRR & (1u << 5)) != 0u);
    led.set(false);
    check("GPIO clear BRR", (GPIOA->BRR & (1u << 5)) != 0u);
    GPIOA->IDR = (1u << 5);
    led.toggle();
    check("GPIO toggle BRR", (GPIOA->BRR & (1u << 5)) != 0u);
    check("GPIO RCC", (RCC->APB2ENR & RCC_APB2ENR_IOPAEN) != 0u);

    // I2C1 на PB6/PB7: AF open-drain (CNF=11, MODE=11 -> 0xF).
    const board::Pin scl_pin = board::kPins.pin(board::Signal::I2cScl, 1u);
    const board::Pin sda_pin = board::kPins.pin(board::Signal::I2cSda, 1u);
    check("I2C1_SCL на PB6", scl_pin == board::Pin{board::Port::B, 6u});
    check("I2C1_SDA на PB7", sda_pin == board::Pin{board::Port::B, 7u});
    GpioPin scl{GPIOB, 6u};
    GpioPin sda{GPIOB, 7u};
    hal::GpioConfig af_od{};
    af_od.mode = hal::GpioMode::Alternate;
    af_od.open_drain = true;
    check("I2C SCL AF_OD configure", scl.configure(af_od) == Status::Ok);
    check("I2C SDA AF_OD configure", sda.configure(af_od) == Status::Ok);
    check("PB6 AF_OD: MODE=11 CNF=11",
          ((GPIOB->CRL >> 24u) & 0xFu) == 0xFu);
    check("PB7 AF_OD: MODE=11 CNF=11",
          ((GPIOB->CRL >> 28u) & 0xFu) == 0xFu);
    hal::GpioConfig out_od{};
    out_od.mode = hal::GpioMode::Output;
    out_od.open_drain = true;
    out_od.speed = hal::GpioSpeed::Low;
    GpioPin od_out{GPIOB, 8u};
    check("Output open-drain configure", od_out.configure(out_od) == Status::Ok);
    check("PB8 output OD: MODE=10 CNF=01",
          ((GPIOB->CRH >> 0u) & 0xFu) == 0x6u);

    // BSP F103 обязан отдавать I2C1 и настраивать его пины.
    const std::string bsp_h = readFile("src/boards/f103_generic/board.hpp");
    const std::string bsp_cpp = readFile("src/boards/f103_generic/board.cpp");
    check("board.hpp объявляет i2c()",
          bsp_h.find("I2c&   i2c() noexcept;") != std::string::npos);
    check("board.cpp отдаёт I2c::instance()",
          bsp_cpp.find("I2c&   i2c() noexcept { return I2c::instance(); }") !=
              std::string::npos);
    check("board::init настраивает I2C1 пины",
          bsp_cpp.find("board::Signal::I2cScl") != std::string::npos &&
          bsp_cpp.find("board::Signal::I2cSda") != std::string::npos &&
          bsp_cpp.find("cfg.open_drain = true") != std::string::npos);

    GpioPin sck{GPIOA, 5u};
    GpioPin miso{GPIOA, 6u};
    GpioPin mosi{GPIOA, 7u};
    Spi spi{SPI1, 72000000u, sck, miso, mosi};
    hal::SpiConfig sc{};
    sc.hz = 1000000u;
    sc.mode = 0u;
    check("SPI configure", spi.configure(sc) == Status::Ok);
    check("SPI SPE", (SPI1->CR1 & SPI_CR1_SPE) != 0u);
    check("SPI MSTR", (SPI1->CR1 & SPI_CR1_MSTR) != 0u);
    check("SPI lock", spi.lock(10u) == Status::Ok);
    spi.unlock();

    GpioPin pwm_pin{GPIOA, 0u};
    Pwm pwm{TIM2, 1u, pwm_pin, 72000000u};
    hal::PwmConfig pc{};
    pc.frequency_hz = 1000u;
    pc.duty_percent = 25u;
    check("PWM configure", pwm.configure(pc) == Status::Ok);
    check("PWM PSC", TIM2->PSC == 71u);
    check("PWM ARR", TIM2->ARR == 999u);
    check("PWM duty", TIM2->CCR1 == 250u);
    check("PWM start", pwm.start() == Status::Ok && (TIM2->CR1 & TIM_CR1_CEN) != 0u);

    (void)std::printf("\n%d/%d проверок пройдено", g_total - g_failed, g_total);
    if (g_failed == 0) (void)std::printf(" — все тесты пройдены\n");
    else               (void)std::printf(" — ЕСТЬ ОШИБКИ\n");
    return g_failed == 0 ? 0 : 1;
}
