#pragma once
#include "os/common.hpp"

namespace embed::test {

// Глобальные id каналов DMA1 (config/dma_config.hpp).
constexpr uint8_t kUsart1TxDma = 3u;   // DMA1 Channel4
constexpr uint8_t kUsart1RxDma = 4u;   // DMA1 Channel5
constexpr uint8_t kI2c1TxDma   = 5u;   // DMA1 Channel6
constexpr uint8_t kI2c1RxDma   = 6u;   // DMA1 Channel7

/// Обслужить запросы канала: число перенесённых элементов (0 — не готово).
Size fakeDmaService(uint8_t global_id, Size max_steps = 64u);

/// Обслужить все каналы: битовая маска завершившихся.
uint32_t fakeDmaServiceAll(Size max_steps = 256u);

/// Обработчик прерывания канала (DMA1_ChannelN_IRQHandler).
void fakeDmaIrq(uint8_t global_id);

/// Канал дошёл до конца переноса (TC).
bool fakeDmaComplete(uint8_t global_id);
/// Канал запущен (EN).
bool fakeDmaBusy(uint8_t global_id);
/// Остаток CNDTR.
Size fakeDmaRemaining(uint8_t global_id);
/// Настроено элементов (проверка N-1 у приёма I2C).
Size fakeDmaTotal(uint8_t global_id);
/// Сколько элементов канал реально перенёс.
Size fakeDmaTransferred(uint8_t global_id);

/// Следующий перенос завершится ошибкой канала (TE).
void fakeDmaSetError(uint8_t global_id);

/// Полный сброс модели DMA.
void fakeDmaReset();

}
