// platforms/stm32/flash_stm32.hpp
#pragma once
// Встроенная Flash STM32F1: стирание страницы и программирование half-word.
// Порядок по RM0008: unlock ключами, ожидание BSY=0, CR.PER+AR+STRT, CR.PG
// с ожиданием после каждого half-word, проверка PGERR/WRPRTERR, lock.
// Option bytes и mass erase (CR.MER) не поддерживаются: это работа
// программатора, ошибочный MER стирает и загрузчик. Запись 32-битными
// словами невозможна (medium density — half-word).
// Ожидание BSY ограничено: вечный цикл при отказе железа оставил бы только
// сброс сторожевым таймером без диагностики.

#include "../../os/iplatform.hpp"

namespace embed::stm32::flash {

// Итераций ожидания BSY до отказа (страница стирается ~20-40 мс при 72 МГц).
inline constexpr uint32_t kBusyTimeoutLoops = 2000000u;

// Размер страницы стирания STM32F103 (medium density) — 1 КБ.
uint32_t page_size() noexcept;

// Грануляр программирования — half-word.
uint32_t write_granularity() noexcept;

// Размер Flash из регистра 0x1FFFF7E0 (как у загрузчика), кэшируется:
// на некоторых клонах чтение этого адреса «залипает».
uint32_t capacity_bytes() noexcept;

uint32_t base() noexcept;

// Снять защиту; false — ключи не приняты. Повторный вызов идемпотентен.
bool unlock() noexcept;

void lock() noexcept;

bool locked() noexcept;

// Стереть len байт с addr; addr и len кратны page_size().
bool erase(uint32_t addr, uint32_t len) noexcept;

// Записать len байт по addr; место обязано быть стёртым. Невыровненные края
// дописываются half-word, если второй байт пары равен 0xFF.
bool program(uint32_t addr, const void* data, uint32_t len) noexcept;

// Прочитать len байт (Flash отображена в адресное пространство).
bool read(uint32_t addr, void* data, uint32_t len) noexcept;

// Таблица для platform::ops().
const platform::FlashOps& ops() noexcept;

} // namespace embed::stm32::flash
