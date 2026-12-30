#pragma once
#include <cstdint>

namespace embed::config {

// Карта DMA только для STM32F1 (DMA1, 7 каналов); F4/G4 — dma_map_m4.hpp.
// DMA2 у F103 физически нет: его каналы не описывать (иначе запись в несуществующие регистры и HardFault).
constexpr uint8_t DMA1_CHANNELS = 7;
constexpr uint8_t DMA2_CHANNELS = 0;
constexpr uint8_t TOTAL_CHANNELS = DMA1_CHANNELS + DMA2_CHANNELS;

/// Глубина статической очереди арбитра каналов (~130 Б на слот); -DMCFRAME_DMA_ARBITER_JOBS=n.
#ifndef MCFRAME_DMA_ARBITER_JOBS
#define MCFRAME_DMA_ARBITER_JOBS 4
#endif
constexpr uint16_t DMA_ARBITER_JOBS = MCFRAME_DMA_ARBITER_JOBS;

/// Запросы DMA: строгое перечисление, опечатка — ошибка компиляции.
enum class DmaRequest : uint8_t {
    None = 0,

    Adc1,

    Spi1Rx,
    Spi1Tx,

    Spi2Rx,
    Spi2Tx,

    Usart1Tx,
    Usart1Rx,

    Usart2Rx,
    Usart2Tx,

    Usart3Tx,
    Usart3Rx,

    I2c1Tx,
    I2c1Rx,

    Count_
};

/// Описание запроса: допустимые каналы (возможны альтернативные маппинги).
struct DeviceMapping {
    DmaRequest request;
    uint8_t    channels[2];
    uint8_t    channel_count;
};

// Соответствие по RM0008, таблица 78 (DMA1). channels[] — глобальные id
// каналов (0..6); аппаратный номер канала = id + 1 (см. global_id_to_hw).
inline constexpr DeviceMapping mappings[] = {
    { DmaRequest::Adc1,     {0},    1 },
    { DmaRequest::Spi1Rx,   {1},    1 },
    { DmaRequest::Spi1Tx,   {2},    1 },
    { DmaRequest::Spi2Rx,   {3},    1 },
    { DmaRequest::Spi2Tx,   {4},    1 },
    { DmaRequest::Usart1Tx, {3},    1 },
    { DmaRequest::Usart1Rx, {4},    1 },
    { DmaRequest::Usart2Rx, {5},    1 },
    { DmaRequest::Usart2Tx, {6},    1 },
    { DmaRequest::Usart3Tx, {1},    1 },
    { DmaRequest::Usart3Rx, {2},    1 },
    { DmaRequest::I2c1Tx,   {5},    1 },
    { DmaRequest::I2c1Rx,   {6},    1 },
};

inline constexpr uint8_t mappings_count = sizeof(mappings) / sizeof(mappings[0]);

/// Имя запроса для логов.
inline const char* request_name(DmaRequest r) noexcept {
    switch (r) {
        case DmaRequest::None:     return "None";
        case DmaRequest::Adc1:     return "ADC1";
        case DmaRequest::Spi1Rx:   return "SPI1_RX";
        case DmaRequest::Spi1Tx:   return "SPI1_TX";
        case DmaRequest::Spi2Rx:   return "SPI2_RX";
        case DmaRequest::Spi2Tx:   return "SPI2_TX";
        case DmaRequest::Usart1Tx: return "USART1_TX";
        case DmaRequest::Usart1Rx: return "USART1_RX";
        case DmaRequest::Usart2Rx: return "USART2_RX";
        case DmaRequest::Usart2Tx: return "USART2_TX";
        case DmaRequest::Usart3Tx: return "USART3_TX";
        case DmaRequest::Usart3Rx: return "USART3_RX";
        case DmaRequest::I2c1Tx:   return "I2C1_TX";
        case DmaRequest::I2c1Rx:   return "I2C1_RX";
        case DmaRequest::Count_:   return "?";
    }
    return "?";
}

} // namespace embed::config
