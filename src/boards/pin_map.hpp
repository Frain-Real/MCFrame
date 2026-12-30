// Декларативная карта пинов: роль/инстанс/AF на физических ногах, проверяется
// на этапе компиляции (конфликт пинов или слота -> static_assert). Модель
// статическая: одна нога и один функциональный слот объявляются один раз.
#pragma once

#include <cstddef>
#include <cstdint>

namespace board {

/// Порт GPIO. None — «пин не задан» (ловим забытую инициализацию).
enum class Port : uint8_t {
    None = 0,
    A, B, C, D, E, F, G, H
};

/// Физический пин: порт + номер 0..15.
struct Pin {
    Port    port   = Port::None;
    uint8_t number = 0u;

    constexpr bool valid() const noexcept {
        return port != Port::None && number < 16u;
    }

    constexpr bool operator==(const Pin& other) const noexcept {
        return port == other.port && number == other.number;
    }
    constexpr bool operator!=(const Pin& other) const noexcept {
        return !(*this == other);
    }
};

/// Роль пина в плате (не функция SoC): AF-номер и инстанс задаются отдельно,
/// поэтому карта общая для F1 (без AF) и F4/G4 (с AF).
enum class Signal : uint8_t {
    Gpio = 0,
    Led,
    Button,
    UartTx,
    UartRx,
    UartCts,
    UartRts,
    SpiSck,
    SpiMiso,
    SpiMosi,
    SpiCs,
    I2cScl,
    I2cSda,
    Adc,
    Pwm,
    Exti,
    UsbDm,
    UsbDp,
    CanTx,
    CanRx,
};

/// Строка карты: instance — номер периферии (USART1 → 1, TIM2 → 2, ADC1 → 1;
/// для GPIO/LED/Button — логический), alternate — AF для F4/G4 (0 — не задан),
/// channel — канал внутри периферии (PWM 1..4, ADC-канал, CS 0..; иначе 0).
struct PinUse {
    Pin      pin{};
    Signal   signal = Signal::Gpio;
    uint8_t  instance = 0u;
    uint8_t  alternate = 0u;
    uint8_t  channel = 0u;
};

/// GPIO/LED/Button не занимают слот периферии (несколько LED/кнопок законны);
/// остальной сигнал (signal, instance, channel) не может быть на двух ногах.
constexpr bool unique_slot(Signal signal) noexcept {
    switch (signal) {
        case Signal::Gpio:
        case Signal::Led:
        case Signal::Button:
            return false;
        default:
            return true;
    }
}

/// Нужен ли сигналу AF-номер (для проверки диапазона).
constexpr bool needs_alternate(Signal signal) noexcept {
    switch (signal) {
        case Signal::Gpio:
        case Signal::Led:
        case Signal::Button:
        case Signal::Adc:
        case Signal::Exti:
            return false;
        default:
            return true;
    }
}

/// Карта фиксированного размера, известного на этапе компиляции.
template <std::size_t N>
struct PinMap {
    PinUse uses[N]{};

    constexpr std::size_t size() const noexcept { return N; }

    /// Найти использование по слоту. nullptr — слот не объявлен.
    constexpr const PinUse* find(Signal signal, uint8_t instance,
                                 uint8_t channel = 0u) const noexcept {
        for (std::size_t i = 0u; i < N; ++i) {
            if (uses[i].signal == signal &&
                uses[i].instance == instance &&
                uses[i].channel == channel) {
                return &uses[i];
            }
        }
        return nullptr;
    }

    constexpr bool has(Signal signal, uint8_t instance,
                       uint8_t channel = 0u) const noexcept {
        return find(signal, instance, channel) != nullptr;
    }

    /// Пин слота или невалидный Pin, если слот не объявлен.
    constexpr Pin pin(Signal signal, uint8_t instance,
                      uint8_t channel = 0u) const noexcept {
        const PinUse* use = find(signal, instance, channel);
        return (use != nullptr) ? use->pin : Pin{};
    }

    /// AF-номер слота (0, если слот не объявлен или AF не задан).
    constexpr uint8_t alternate(Signal signal, uint8_t instance,
                                uint8_t channel = 0u) const noexcept {
        const PinUse* use = find(signal, instance, channel);
        return (use != nullptr) ? use->alternate : 0u;
    }

    /// Число конфликтов карты (0 — годна): повтор ноги, повтор слота,
    /// невалидный номер пина, AF > 15.
    constexpr std::size_t conflicts() const noexcept {
        std::size_t bad = 0u;
        for (std::size_t i = 0u; i < N; ++i) {
            if (!uses[i].pin.valid()) ++bad;
            if (needs_alternate(uses[i].signal) && uses[i].alternate > 15u) ++bad;

            for (std::size_t j = i + 1u; j < N; ++j) {
                if (uses[i].pin == uses[j].pin) ++bad;

                if (unique_slot(uses[i].signal) &&
                    uses[i].signal == uses[j].signal &&
                    uses[i].instance == uses[j].instance &&
                    uses[i].channel == uses[j].channel) {
                    ++bad;
                }
            }
        }
        return bad;
    }

    /// Карта пригодна: все пины заданы, конфликтов нет.
    constexpr bool valid() const noexcept { return conflicts() == 0u; }
};

/// Проверка карты без обращения к объекту (удобно для static_assert).
template <std::size_t N>
constexpr bool pins_valid(const PinMap<N>& map) noexcept {
    return map.valid();
}

/// Описание платы: имя + карта. Имя — для диагностики/печати, не для логики.
template <std::size_t N>
struct BoardPins {
    const char* name = nullptr;
    PinMap<N>   map{};

    constexpr bool valid() const noexcept { return map.valid(); }
};

} // namespace board
