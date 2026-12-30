#pragma once
// Модель энергонезависимой памяти для mock-сборки: стирание в 0xFF, запись
// только 1->0 и кратно granularity, unlock для защищённой памяти, инъекции
// отказов. Два носителя: встроенная Flash 128 КБ (страница 1 КБ, half-word)
// и внешняя память 64 КБ (страница 4 КБ, без защиты).
#include "../../os/iplatform.hpp"

namespace embed::mock_platform {

class FlashModel {
public:
    // lockable: у встроенной Flash STM32 есть CR.LOCK, у внешней —
    // снимать нечего (модель должна вести себя как плата).
    FlashModel(uint8_t* memory, uint32_t capacity,
               uint32_t page_size, uint32_t granularity,
               bool lockable = true) noexcept
        : mem_(memory), cap_(capacity), page_(page_size), gran_(granularity),
          lockable_(lockable), locked_(lockable) {}

    FlashModel(const FlashModel&)            = delete;
    FlashModel& operator=(const FlashModel&) = delete;

    // Сброс: память стёрта, защита взведена, счётчики и инъекции убраны.
    void reset() noexcept {
        for (uint32_t i = 0u; i < cap_; ++i) mem_[i] = 0xFFu;
        locked_          = lockable_;
        unlock_fails_    = false;
        erase_fails_     = false;
        erase_fails_from = 0u;
        program_fails_   = false;
        write_drops_     = false;
        write_drops_from = 0u;
        erases_          = 0u;
        programs_        = 0u;
        bytes_written_   = 0u;
        refused_         = 0u;
    }

    // Стереть всё (модель «новая микросхема»).
    void fill_erased() noexcept {
        for (uint32_t i = 0u; i < cap_; ++i) mem_[i] = 0xFFu;
    }

    uint8_t* buffer() noexcept { return mem_; }

    // Заполнить «прошивкой» — имитация уже записанного образа.
    void preload(uint32_t offset, const void* data, uint32_t len) noexcept {
        const auto* p = static_cast<const uint8_t*>(data);
        for (uint32_t i = 0u; i < len && (offset + i) < cap_; ++i) {
            mem_[offset + i] = p[i];
        }
    }

    bool unlock_fails_  = false;   ///< unlock() не срабатывает (Option Bytes)
    bool erase_fails_   = false;   ///< стирание возвращает отказ
    // С какого смещения включается отказ стирания (метаданные стираются честно).
    uint32_t erase_fails_from = 0u;
    bool program_fails_ = false;   ///< программирование возвращает отказ
    bool write_drops_   = false;   ///< запись «проходит», но в память не попадает
    // С какого смещения включается подмена записи (метаданные пишутся честно).
    uint32_t write_drops_from = 0u;

    uint32_t erases_        = 0u;
    uint32_t programs_      = 0u;
    uint32_t bytes_written_ = 0u;
    uint32_t refused_       = 0u;   ///< отказов из-за записи в нестёртое место

    bool locked() const noexcept { return locked_; }
    uint32_t capacity() const noexcept { return cap_; }
    uint32_t page_size() const noexcept { return page_; }
    uint32_t granularity() const noexcept { return gran_; }

    bool unlock() noexcept {
        if (unlock_fails_) return false;
        locked_ = false;
        return true;
    }

    void lock() noexcept { locked_ = true; }

    bool erase(uint32_t offset, uint32_t len) noexcept {
        if (locked_) return false;
        if (erase_fails_ && offset >= erase_fails_from) return false;
        if (page_ == 0u || (offset % page_) != 0u || (len % page_) != 0u) return false;
        if (offset > cap_ || (cap_ - offset) < len) return false;

        for (uint32_t i = 0u; i < len; ++i) mem_[offset + i] = 0xFFu;
        ++erases_;
        return true;
    }

    bool program(uint32_t offset, const void* data, uint32_t len) noexcept {
        if (locked_ || program_fails_) return false;
        if (data == nullptr && len != 0u) return false;
        if (offset > cap_ || (cap_ - offset) < len) return false;

        const auto* src = static_cast<const uint8_t*>(data);
        // Носитель принимает только целые порции; выравнивание — забота
        // вызывающего (OTA дописывает хвост значением 0xFF).
        if (gran_ > 1u && ((offset % gran_) != 0u || (len % gran_) != 0u)) {
            return false;
        }
        // Сначала проверяем всё, потом пишем: частичная запись на железе
        // оставляет «полузаписанное» состояние.
        for (uint32_t i = 0u; i < len; ++i) {
            if ((mem_[offset + i] & src[i]) != src[i]) {
                ++refused_;
                return false;      // бит 0 -> 1 не записывается
            }
        }
        // «Ok», но в памяти ничего не изменилось (износ Flash).
        if (write_drops_ && offset >= write_drops_from) return true;

        for (uint32_t i = 0u; i < len; ++i) mem_[offset + i] &= src[i];
        ++programs_;
        bytes_written_ += len;
        return true;
    }

    bool read(uint32_t offset, void* data, uint32_t len) noexcept {
        if (data == nullptr && len != 0u) return false;
        if (offset > cap_ || (cap_ - offset) < len) return false;
        auto* dst = static_cast<uint8_t*>(data);
        for (uint32_t i = 0u; i < len; ++i) dst[i] = mem_[offset + i];
        return true;
    }

    // Испортить байт в носителе — проверка, что сервис читает данные.
    void poke(uint32_t offset, uint8_t value) noexcept {
        if (offset < cap_) mem_[offset] = value;
    }

private:
    uint8_t* mem_  = nullptr;
    uint32_t cap_  = 0u;
    uint32_t page_ = 0u;
    uint32_t gran_ = 1u;
    bool     lockable_ = true;
    bool     locked_ = true;
};

// Встроенная Flash: 128 КБ, страница 1 КБ, half-word — как у STM32F103RB.
FlashModel& flash_model() noexcept;

// Внешняя память (SPI-flash): 64 КБ, страницы 4 КБ, без защиты от записи.
FlashModel& ext_rom_model() noexcept;

// Таблицы для platform::ops().
const platform::FlashOps& mock_flash_ops() noexcept;

} // namespace embed::mock_platform
