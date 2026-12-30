// USART2/USART3 на F1: тот же async-автомат, что у USART1, но APB1 и свои IRQ/DMA.
#include "stm32_regs_fake.hpp"
#include "uart_stm32.hpp"

#include <cstdio>
#include <cstring>

using namespace embed;

namespace {

int g_failed = 0;
int g_total = 0;

void check(const char* what, bool ok) {
    ++g_total;
    if (!ok) ++g_failed;
    std::printf("  [%s] %s\n", ok ? "OK  " : "FAIL", what);
}

async::completion& token() {
    static async::completion t;
    return t;
}

void beginToken(Size expected_timeout_ms = 100u) {
    token().reset(async::WaitPolicy::Timeout, expected_timeout_ms);
    token().begin();
}

bool readWith(embed::stm32::UartDriver2& u, async::Strategy strategy,
              const char* text, char* out, Size len) {
    (void)strategy;
    beginToken();
    if (u.setCompletion(token()) != Status::Ok) return false;
    if (u.startRead(out, len) != Status::Ok) return false;
    test::g_usart2.feed(text, std::strlen(text));
    if (strategy == async::Strategy::Polling) u.pollOnIrq();
    else                                       u.onIrq();
    return token().done() && token().transferred() == std::strlen(text);
}

}

int main() {
    std::printf("=== F1 USART2/USART3 ===\n");

    test::fakeReset();
    auto& u2 = embed::stm32::UartDriver2::instance();
    auto& u3 = embed::stm32::UartDriver3::instance();

    embed::stm32::UartDriver2::Config c2{};
    c2.baudRate = 9600u;
    c2.strategy = async::Strategy::Polling;
    check("USART2 configure", u2.configure(c2) == Status::Ok);
    check("USART2 APB1 clock", (test::g_rcc.regs.APB1ENR & RCC_APB1ENR_USART2EN) != 0u);
    check("USART2 BRR от 36 МГц", (test::g_usart2.regs.BRR & 0xFFFFu) == (36000000u + 4800u) / 9600u);
    check("USART2 NVIC выключен в Polling", !test::g_nvic.enabled(static_cast<uint32_t>(USART2_IRQn)));

    char buf[8]{};
    check("USART2 Polling read", readWith(u2, async::Strategy::Polling, "AB", buf, 2u));
    check("USART2 Polling data", buf[0] == 'A' && buf[1] == 'B');

    c2.strategy = async::Strategy::Async;
    check("USART2 Async configure", u2.configure(c2) == Status::Ok);
    check("USART2 NVIC включён", test::g_nvic.enabled(static_cast<uint32_t>(USART2_IRQn)));
    std::memset(buf, 0, sizeof(buf));
    check("USART2 Async onIrq read", readWith(u2, async::Strategy::Async, "CD", buf, 2u));
    check("USART2 Async data", buf[0] == 'C' && buf[1] == 'D');

    check("USART2 DMA Tx route", embed::stm32::UartDriver2::kTxRequest == config::DmaRequest::Usart2Tx);
    check("USART2 DMA Rx route", embed::stm32::UartDriver2::kRxRequest == config::DmaRequest::Usart2Rx);

    test::fakeReset();
    embed::stm32::UartDriver3::Config c3{};
    c3.baudRate = 115200u;
    c3.strategy = async::Strategy::Async;
    check("USART3 configure", u3.configure(c3) == Status::Ok);
    check("USART3 APB1 clock", (test::g_rcc.regs.APB1ENR & RCC_APB1ENR_USART3EN) != 0u);
    check("USART3 BRR от 36 МГц", (test::g_usart3.regs.BRR & 0xFFFFu) == (36000000u + 57600u) / 115200u);
    check("USART3 NVIC включён", test::g_nvic.enabled(static_cast<uint32_t>(USART3_IRQn)));
    check("USART3 DMA Tx route", embed::stm32::UartDriver3::kTxRequest == config::DmaRequest::Usart3Tx);
    check("USART3 DMA Rx route", embed::stm32::UartDriver3::kRxRequest == config::DmaRequest::Usart3Rx);

    // Полная карта запросов RM0008 (таблица 78): глобальный id -> аппаратный канал.
    struct Expected {
        config::DmaRequest request;
        uint8_t            hw_channel;
    };
    const Expected expected[] = {
        { config::DmaRequest::Adc1,     1u },
        { config::DmaRequest::Spi1Rx,   2u },
        { config::DmaRequest::Spi1Tx,   3u },
        { config::DmaRequest::Spi2Rx,   4u },
        { config::DmaRequest::Spi2Tx,   5u },
        { config::DmaRequest::Usart1Tx, 4u },
        { config::DmaRequest::Usart1Rx, 5u },
        { config::DmaRequest::Usart2Rx, 6u },
        { config::DmaRequest::Usart2Tx, 7u },
        { config::DmaRequest::Usart3Tx, 2u },
        { config::DmaRequest::Usart3Rx, 3u },
        { config::DmaRequest::I2c1Tx,   6u },
        { config::DmaRequest::I2c1Rx,   7u },
    };
    bool mapping_ok = true;
    for (const auto& e : expected) {
        bool found = false;
        for (const auto& m : config::mappings) {
            if (m.request != e.request) continue;
            found = true;
            if (m.channel_count != 1u || m.channels[0] + 1u != e.hw_channel) {
                mapping_ok = false;
                std::printf("  [FAIL] %s maps to id %u, expected hw channel %u\n",
                            config::request_name(e.request), m.channels[0], e.hw_channel);
            }
        }
        if (!found) {
            mapping_ok = false;
            std::printf("  [FAIL] %s missing from DMA map\n", config::request_name(e.request));
        }
    }
    check("все запросы DMA1 разложены по каналам RM0008", mapping_ok);

    std::memset(buf, 0, sizeof(buf));
    beginToken();
    check("USART3 setCompletion", u3.setCompletion(token()) == Status::Ok);
    check("USART3 startRead", u3.startRead(buf, 3u) == Status::Ok);
    test::g_usart3.feed("XYZ", 3u);
    u3.onIrq();
    check("USART3 Async read", token().done() && token().transferred() == 3u);
    check("USART3 Async data", buf[0] == 'X' && buf[1] == 'Y' && buf[2] == 'Z');

    std::printf("%d/%d проверок пройдено%s\n", g_total - g_failed, g_total,
                g_failed == 0 ? " — все тесты пройдены" : " — ЕСТЬ ОШИБКИ");
    return g_failed == 0 ? 0 : 1;
}
