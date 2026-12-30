// os/ota/ota_storage.hpp
#pragma once
// ---------------------------------------------------------------------------
// ГДЕ ХРАНИТСЯ НОВАЯ ПРОШИВКА.
//
// Модуль OTA не знает, что такое «внутренняя Flash», «SPI-флешка» или «буфер
// в ОЗУ»: он работает с абстракцией Storage и двумя смещениями — где лежат
// МЕТАДАННЫЕ и где лежат СЛОТЫ. Поэтому одна и та же логика приёма, проверки
// и активации работает и на STM32F103 с двумя слотами в 128 КБ Flash, и на
// плате с внешней микросхемой, и на стенде с буфером в памяти.
//
// ─────────────────────────── МОДЕЛЬ ХРАНИЛИЩА ───────────────────────────────
//
//   offset 0                meta_offset          slot_offset[0]  slot_offset[1]
//   │                      │                    │               │
//   │   (что угодно —      │  2 страницы мета-  │  образ A      │  образ B
//   │    например код или  │  данных: основная  │  (слот)       │  (слот)
//   │    ничего)           │  и резервная копия │               │
//
// ПОЧЕМУ МЕТАДАННЫЕ — ОТДЕЛЬНЫЕ СТРАНИЦЫ, А НЕ ЗАГОЛОВОК ОБРАЗА
// Запись состояния (сколько байт принято и какая CRC на этой длине) делается
// НЕСКОЛЬКО РАЗ за передачу — это то, что позволяет продолжить обрывок после
// потери питания. На NOR-flash «перезаписать» байт нельзя: сначала стирается
// страница целиком. Если бы состояние лежало в начале образа, каждое
// сохранение стирало бы уже принятые данные. Поэтому:
//   * метаданные — две страницы, которые стираются по очереди (2 копии
//     дают возможность писать поверх СТАРОЙ копии, не теряя новую);
//   * образ — пишется строго вперёд, по одному разу на байт до следующего
//     стирания слота.
//
// ПОЧЕМУ ДВЕ КОПИИ, А НЕ ОДНА
// Стирание + запись копии не атомарны: сбой питания между ними оставил бы
// «полустёртую» запись, и о состоянии не узнал бы никто. Две копии с
// счётчиком seq решают это: пока пишется младшая копия, старшая остаётся
// целой; при чтении берётся копия с БОЛЬШИМ seq и целой CRC32.
// ---------------------------------------------------------------------------

#include "ota_protocol.hpp"

namespace embed::ota {

// ─────────────────────────────── Интерфейс ─────────────────────────────────
//
// Требования к реализации (они же — то, на что опирается сервис):
//   1. write() принимает любое смещение и длину, но носитель, который физически
//      не умеет программировать одиночный байт (NOR-flash: half-word у STM32F1),
//      ВПРАВЕ ОТКАЗАТЬ (InvalidArg/HardwareError) вместо того, чтобы
//      договариваться «наполовину». Тогда выравнивать обязан вызывающий, и
//      сервис OTA это делает: он пишет только порции, кратные
//      write_granularity(), а последнюю добивает значением 0xFF в свободной
//      части слота. Так ни один байт не программируется дважды (для F1 это
//      запрещено: изменение содержимого требует стирания страницы).
//   2. Стирание — обязательное и явное: запись в нестёртое место на
//      NOR-flash физически невозможна. Сервис стирает слот ДО первой записи.
//   3. Отказ не «съедается»: если erase()/write() вернул ошибку, сервис
//      обязан прекратить приём и не помечать слот готовым (иначе устройство
//      загрузит полузаписанный образ).
//   4. read() честно возвращает то, что лежит в носителе. Именно на нём
//      строится проверка «записалось ли» — доверять только коду возврата
//      write() нельзя: у NOR-flash бывают «полузаписанные» ячейки.

class Storage {
public:
    virtual ~Storage() = default;

    Storage(const Storage&)            = delete;
    Storage& operator=(const Storage&) = delete;
    Storage(Storage&&)                 = delete;
    Storage& operator=(Storage&&)      = delete;

    /// Подготовка носителя (unlock, включение питания внешней микросхемы).
    /// Может физически ничего не делать — возврат Ok обязателен.
    virtual Status begin() noexcept { return Status::Ok; }

    /// Освобождение носителя (lock). Вызывается сервисом в конце операции.
    virtual void end() noexcept {}

    /// Ёмкость носителя в байтах (адресное пространство смещений).
    virtual uint32_t capacity() const noexcept = 0;

    /// Грануляр стирания: стирать можно только блоки, кратные этой величине
    /// (и по адресу, кратному ей). 0 — стирание не нужно (ОЗУ).
    virtual uint32_t page_size() const noexcept = 0;

    /// Грануляр программирования: минимальная порция, которую носитель готов
    /// принять (2 — half-word у STM32F1). 0/1 — запись побайтная.
    /// Сервис использует это число только для диагностики и расчёта
    /// минимального шага checkpoint; выравнивает драйвер.
    virtual uint32_t write_granularity() const noexcept { return 1u; }

    /// Стирание. offset кратен page_size(), len — тоже.
    virtual Status erase(uint32_t offset, uint32_t len) noexcept = 0;

    /// Запись без стирания: место обязано быть стёртым заранее.
    virtual Status write(uint32_t offset, const void* data, uint32_t len) noexcept = 0;

    /// Чтение.
    virtual Status read(uint32_t offset, void* data, uint32_t len) noexcept = 0;

    /// Носитель энергозависимый (ОЗУ): после сброса содержимое исчезнет,
    /// поэтому «продолжить после потери питания» на нём невозможно, а
    /// проверка прочитанного ничего не доказывает.
    virtual bool is_volatile() const noexcept { return false; }

    /// Имя для логов/отчётов.
    virtual const char* name() const noexcept = 0;

    /// Заполнить участок значением «стёрто» — нужно только для ОЗУ-моделей,
    /// чтобы запись была похожа на запись в стёртую Flash.
    virtual Status erase_fill(uint32_t offset, uint32_t len) noexcept {
        return erase(offset, len);
    }

protected:
    /// Объявленный копирующий конструктор подавил бы неявный по умолчанию,
    /// поэтому он объявлен явно: носители — статические объекты.
    Storage() noexcept = default;
};

// ──────────────────────────── Носитель в памяти ───────────────────────────
//
// ОЗУ, внешняя RAM, участок, отображённый в адресное пространство, или буфер
// теста. Штатное применение — стенд и «принять образ в память, чтобы потом
// записать его во Flash из загрузчика».

class MemoryStorage : public Storage {
public:
    MemoryStorage() noexcept = default;

    /// Привязать буфер. Буфер принадлежит приложению (статический массив,
    /// внешняя RAM, куча) — модуль память не выделяет.
    void attach(uint8_t* buffer, uint32_t len, bool volatile_memory = true) noexcept {
        buf_ = buffer;
        len_ = (buffer == nullptr) ? 0u : len;
        volatile_ = volatile_memory;
        if (buf_ != nullptr) {
            for (uint32_t i = 0u; i < len_; ++i) buf_[i] = 0xFFu;
        }
    }

    uint32_t capacity() const noexcept override { return len_; }
    uint32_t page_size() const noexcept override { return 1u; }
    uint32_t write_granularity() const noexcept override { return 1u; }
    bool     is_volatile() const noexcept override { return volatile_; }
    const char* name() const noexcept override { return "memory"; }

    Status erase(uint32_t offset, uint32_t len) noexcept override {
        return erase_fill(offset, len);
    }

    Status erase_fill(uint32_t offset, uint32_t len) noexcept override {
        if (!range_ok(offset, len)) return Status::InvalidArg;
        for (uint32_t i = 0u; i < len; ++i) buf_[offset + i] = 0xFFu;
        return Status::Ok;
    }

    Status write(uint32_t offset, const void* data, uint32_t len) noexcept override {
        if (!range_ok(offset, len) || (data == nullptr && len != 0u)) return Status::InvalidArg;
        const auto* src = static_cast<const uint8_t*>(data);
        for (uint32_t i = 0u; i < len; ++i) {
            // Как во Flash: единичные биты можно только сбрасывать.
            buf_[offset + i] &= src[i];
        }
        return Status::Ok;
    }

    Status read(uint32_t offset, void* data, uint32_t len) noexcept override {
        if (!range_ok(offset, len) || (data == nullptr && len != 0u)) return Status::InvalidArg;
        auto* dst = static_cast<uint8_t*>(data);
        for (uint32_t i = 0u; i < len; ++i) dst[i] = buf_[offset + i];
        return Status::Ok;
    }

    uint8_t* buffer() const noexcept { return buf_; }

private:
    bool range_ok(uint32_t offset, uint32_t len) const noexcept {
        if (buf_ == nullptr) return false;
        if (offset > len_) return false;
        return (len_ - offset) >= len;
    }

    uint8_t* buf_ = nullptr;
    uint32_t len_ = 0u;
    bool     volatile_ = true;
};

// ──────────────────────── Носитель: внешняя ROM платформы ──────────────────
//
// Тонкая обёртка над контрактом platform::ops()::ext_rom_* (SPI-flash, SD,
// FRAM — что именно, решает платформа). Ядро не знает ни команд, ни шины:
// их знает платформенный код в src/platforms/<цель>.

class ExtRomStorage : public Storage {
public:
    explicit ExtRomStorage(uint32_t page_size = 4096u) noexcept : page_(page_size) {}

    void set_page_size(uint32_t page_size) noexcept { page_ = page_size; }

    Status begin() noexcept override {
        if (!available()) return Status::NotSupported;
        return Status::Ok;
    }

    uint32_t capacity() const noexcept override {
        if (!platform::ops().has_ext_rom()) return 0u;
        const Size cap = platform::ops().ext_rom_capacity();
        return (cap > 0xFFFFFFFFu) ? 0xFFFFFFFFu : static_cast<uint32_t>(cap);
    }

    uint32_t page_size() const noexcept override { return page_; }
    uint32_t write_granularity() const noexcept override { return 1u; }
    const char* name() const noexcept override { return "ext_rom"; }

    Status erase(uint32_t offset, uint32_t len) noexcept override {
        if (!available()) return Status::NotSupported;
        if (page_ == 0u || (offset % page_) != 0u || (len % page_) != 0u) {
            return Status::InvalidArg;
        }
        return platform::ops().ext_rom_erase(offset, len) ? Status::Ok : Status::HardwareError;
    }

    Status write(uint32_t offset, const void* data, uint32_t len) noexcept override {
        if (!available()) return Status::NotSupported;
        if (data == nullptr && len != 0u) return Status::InvalidArg;
        return platform::ops().ext_rom_write(offset, static_cast<const uint8_t*>(data), len)
                 ? Status::Ok : Status::HardwareError;
    }

    Status read(uint32_t offset, void* data, uint32_t len) noexcept override {
        if (!available()) return Status::NotSupported;
        if (data == nullptr && len != 0u) return Status::InvalidArg;
        return platform::ops().ext_rom_read(offset, static_cast<uint8_t*>(data), len)
                 ? Status::Ok : Status::HardwareError;
    }

private:
    static bool available() noexcept {
        return platform::ops().has_ext_rom() &&
               platform::ops().ext_rom_read  != nullptr &&
               platform::ops().ext_rom_write != nullptr &&
               platform::ops().ext_rom_erase != nullptr;
    }

    uint32_t page_ = 4096u;
};

// ───────────────────── Носитель: встроенная Flash платформы ────────────────
//
// Драйвер встроенной Flash живёт в платформе (unlock/erase/program — регистры,
// свои для каждого семейства). Здесь — только приведение его к Storage и
// ОКНО: сервис OTA работает не со всей Flash, а с заданным участком, чтобы
// случайная ошибка в смещении не стёрла код работающей прошивки.
//
// Смещения в этом носителе — АБСОЛЮТНЫЕ адреса Flash минус её базовый адрес
// (обычно 0x08000000 у STM32), то есть «адрес в пространстве Flash».

class InternalFlashStorage : public Storage {
public:
    InternalFlashStorage() noexcept = default;

    /// Окно внутри Flash. window_offset отсчитывается от base() платформы.
    InternalFlashStorage(uint32_t window_offset, uint32_t window_len) noexcept
        : window_offset_(window_offset), window_len_(window_len) {}

    void set_window(uint32_t window_offset, uint32_t window_len) noexcept {
        window_offset_ = window_offset;
        window_len_    = window_len;
    }

    static bool available() noexcept {
        const platform::FlashOps* f = platform::ops().flash;
        return f != nullptr && f->erase != nullptr && f->program != nullptr &&
               f->read != nullptr && f->unlock != nullptr;
    }

    Status begin() noexcept override {
        if (!available()) return Status::NotSupported;
        // Флаг выставляется ПО РЕЗУЛЬТАТУ, а не до вызова: иначе при неудачном
        // unlock() объект считал бы себя разблокированным и «взводил защиту»
        // в end(), ничего не взведя.
        const bool ok = platform::ops().flash->unlock();
        locked_ = !ok;
        return ok ? Status::Ok : Status::HardwareError;
    }

    void end() noexcept override {
        if (available() && !locked_ && platform::ops().flash->lock != nullptr) {
            platform::ops().flash->lock();
            locked_ = true;
        }
    }

    uint32_t capacity() const noexcept override {
        if (!available()) return 0u;
        const uint32_t full = platform::ops().flash->capacity();
        if (window_offset_ >= full) return 0u;      // окно за пределами Flash
        const uint32_t left = full - window_offset_;
        return (window_len_ != 0u && window_len_ < left) ? window_len_ : left;
    }

    uint32_t page_size() const noexcept override {
        return available() ? platform::ops().flash->page_size() : 0u;
    }

    uint32_t write_granularity() const noexcept override {
        if (!available()) return 1u;
        const uint32_t g = platform::ops().flash->write_granularity();
        return (g == 0u) ? 1u : g;
    }

    const char* name() const noexcept override { return "internal_flash"; }

    Status erase(uint32_t offset, uint32_t len) noexcept override {
        const uint32_t page = page_size();
        if (!available() || page == 0u) return Status::NotSupported;
        if ((offset % page) != 0u || (len % page) != 0u) return Status::InvalidArg;
        if ((offset + len) < offset || (offset + len) > capacity()) return Status::InvalidArg;
        return platform::ops().flash->erase(platform::ops().flash->base() + offset, len)
                 ? Status::Ok : Status::HardwareError;
    }

    Status write(uint32_t offset, const void* data, uint32_t len) noexcept override {
        if (!available()) return Status::NotSupported;
        if (data == nullptr && len != 0u) return Status::InvalidArg;
        if ((offset + len) < offset || (offset + len) > capacity()) return Status::InvalidArg;
        return platform::ops().flash->program(platform::ops().flash->base() + offset,
                                              data, len)
                 ? Status::Ok : Status::HardwareError;
    }

    Status read(uint32_t offset, void* data, uint32_t len) noexcept override {
        if (!available()) return Status::NotSupported;
        if (data == nullptr && len != 0u) return Status::InvalidArg;
        if ((offset + len) < offset || (offset + len) > capacity()) return Status::InvalidArg;
        return platform::ops().flash->read(platform::ops().flash->base() + offset, data, len)
                 ? Status::Ok : Status::HardwareError;
    }

private:
    uint32_t window_offset_ = 0u;
    uint32_t window_len_    = 0u;
    bool     locked_        = true;
};

// ─────────────────────── Запись состояния (метаданные) ─────────────────────
//
// Что именно хранится про слот. Запись переживает сброс питания — на ней
// держится всё: и продолжение передачи, и решение «что грузить», и попытки
// загрузки (защита от «кирпича» из-за прошивки, которая не стартует).

/// Признак, что запись наша: 'M''C''F''O'.
inline constexpr uint32_t kRecordMagic  = 0x4F46434Du;
inline constexpr uint16_t kRecordFormat = 2u;

/// Вид подписи образа: ECDSA P-256 (r||s, 64 байта) поверх сообщения OTA.
inline constexpr uint8_t kSignKindEcdsaP256 = 1u;

/// Максимальная длина подписи, хранящаяся в метке слота.
inline constexpr uint32_t kRecordSignatureMax = 64u;

/// Флаги проверки в записи (что именно подтверждено).
inline constexpr uint32_t kRecFlagCrcOk      = 1u << 0;   ///< CRC32 образа сошлась
inline constexpr uint32_t kRecFlagHashOk     = 1u << 1;   ///< SHA-256 сошёлся
inline constexpr uint32_t kRecFlagSignOk     = 1u << 2;   ///< подпись проверена
inline constexpr uint32_t kRecFlagReadbackOk = 1u << 3;   ///< прочитанное из носителя сошлось
inline constexpr uint32_t kRecFlagTrial      = 1u << 4;   ///< идёт пробная загрузка

/// Слот «нет» (например: активного слота не знаем).
inline constexpr uint8_t kSlotNone = 0xFFu;

/// Сколько страниц занимает запись ОДНОГО слота: рабочая копия + резервная.
inline constexpr uint32_t kMetaPagesPerSlot = 2u;

/// Сколько страниц метаданных нужно хранилищу всего: по две на каждый слот.
/// Разделение обязательно — состояния работающей и принимаемой прошивок
/// описываются ОДНОВРЕМЕННО, и одна общая пара страниц затирала бы одно
/// другим.
inline constexpr uint32_t kMetaPages = kMetaPagesPerSlot * 2u;

struct SlotRecord {
    uint8_t  slot          = 0u;
    uint8_t  state         = static_cast<uint8_t>(proto::State::Idle);
    uint8_t  hash_kind     = static_cast<uint8_t>(proto::HashKind::None);
    uint8_t  reserved0     = 0u;
    uint32_t seq           = 0u;    ///< счётчик записей: больше — новее
    uint32_t image_size    = 0u;    ///< ожидаемый размер образа
    uint32_t image_crc32   = 0u;    ///< ожидаемая CRC32 (из START/VERIFY)
    uint32_t stored_bytes  = 0u;    ///< непрерывно записано байт
    uint32_t crc_at_stored = 0u;    ///< CRC32 образа на длине stored_bytes
    uint32_t fw_version    = 0u;
    uint32_t boot_attempts = 0u;    ///< сколько раз пытались загрузить
    uint32_t flags         = 0u;    ///< kRecFlag*
    uint8_t  sha256[32]{};          ///< ожидаемый SHA-256 (если hash_kind != None)
    uint8_t  signature_kind = kSignKindEcdsaP256;
    uint8_t  signature_len  = 0u;
    uint8_t  signature[kRecordSignatureMax]{};

    bool crc_ok() const noexcept { return (flags & kRecFlagCrcOk) != 0u; }
    bool verified() const noexcept {
        return proto::state_is_loadable(static_cast<proto::State>(state));
    }
};

/// Размер записи, записанной в носитель (явная раскладка, LE).
inline constexpr uint32_t kSlotRecordSize =
    4u      // magic
    + 2u    // format
    + 1u + 1u   // state, slot
    + 2u    // reserved1
    + 4u    // seq
    + 4u    // image_size
    + 4u    // image_crc32
    + 4u    // stored_bytes
    + 4u    // crc_at_stored
    + 4u    // fw_version
    + 4u    // boot_attempts
    + 4u    // flags
    + 32u   // sha256
    + 1u + 1u + 1u + 1u   // hash_kind, signature_kind, signature_len, reserved2
    + kRecordSignatureMax // signature
    + 2u                  // reserved3
    + 4u;                 // record_crc32
static_assert(kSlotRecordSize == 148u, "SlotRecord: раскладка");

inline void encode_record(uint8_t* out, const SlotRecord& r) noexcept {
    proto::put_u32(out + 0u, kRecordMagic);
    proto::put_u16(out + 4u, kRecordFormat);
    out[6] = r.state;
    out[7] = r.slot;
    proto::put_u16(out + 8u, 0u);
    proto::put_u32(out + 10u, r.seq);
    proto::put_u32(out + 14u, r.image_size);
    proto::put_u32(out + 18u, r.image_crc32);
    proto::put_u32(out + 22u, r.stored_bytes);
    proto::put_u32(out + 26u, r.crc_at_stored);
    proto::put_u32(out + 30u, r.fw_version);
    proto::put_u32(out + 34u, r.boot_attempts);
    proto::put_u32(out + 38u, r.flags);
    for (uint32_t i = 0u; i < 32u; ++i) out[42u + i] = r.sha256[i];
    out[74] = r.hash_kind;
    out[75] = r.signature_kind;
    out[76] = r.signature_len;
    out[77] = 0u;
    for (uint32_t i = 0u; i < kRecordSignatureMax; ++i) {
        out[78u + i] = (i < r.signature_len) ? r.signature[i] : 0u;
    }
    proto::put_u16(out + 142u, 0u);
    // CRC32 — по всем полям выше; сам CRC в расчёт не входит.
    proto::put_u32(out + 144u, proto::image_crc(out, 144u));
}

/// Разобрать запись. false — запись не наша, испорчена или чужого формата.
inline bool decode_record(const uint8_t* in, SlotRecord& r) noexcept {
    if (proto::get_u32(in + 0u) != kRecordMagic) return false;
    if (proto::get_u16(in + 4u) != kRecordFormat) return false;
    if (proto::get_u32(in + 144u) != proto::image_crc(in, 144u)) return false;

    r.state         = in[6];
    r.slot          = in[7];
    r.seq           = proto::get_u32(in + 10u);
    r.image_size    = proto::get_u32(in + 14u);
    r.image_crc32   = proto::get_u32(in + 18u);
    r.stored_bytes  = proto::get_u32(in + 22u);
    r.crc_at_stored = proto::get_u32(in + 26u);
    r.fw_version    = proto::get_u32(in + 30u);
    r.boot_attempts = proto::get_u32(in + 34u);
    r.flags         = proto::get_u32(in + 38u);
    for (uint32_t i = 0u; i < 32u; ++i) r.sha256[i] = in[42u + i];
    r.hash_kind      = in[74];
    r.signature_kind = in[75];
    r.signature_len  = in[76];
    r.reserved0      = 0u;
    if (r.signature_len > kRecordSignatureMax) return false;
    for (uint32_t i = 0u; i < kRecordSignatureMax; ++i) r.signature[i] = in[78u + i];
    return true;
}

/// Хранилище записей: две копии в соседних страницах.
///
/// Копии нужны ровно для одного: писать поверх СТАРОЙ, не теряя новую.
/// Поэтому store() всегда стирает ту страницу, у которой seq меньше, а load()
/// берёт страницу с большим seq и целой CRC32.
class MetaStore {
public:
    MetaStore() noexcept = default;

    Status init(Storage* storage, uint32_t meta_offset) noexcept {
        if (storage == nullptr) return Status::InvalidArg;
        const uint32_t page = storage->page_size();
        if (page == 0u) return Status::NotSupported;   // метаданным нужны страницы
        if (meta_offset % page != 0u) return Status::InvalidArg;
        if ((meta_offset + page * kMetaPagesPerSlot) > storage->capacity()) {
            return Status::InvalidArg;
        }

        storage_ = storage;
        offset_  = meta_offset;
        page_    = page;
        refresh();
        return Status::Ok;
    }

    /// Перечитать обе копии из носителя.
    ///
    /// ПОЧЕМУ ЧИТАТЬ ПРИ КАЖДОМ ОБРАЩЕНИИ, А НЕ ОДИН РАЗ. Метки пишет не один
    /// владелец: их меняет сервис OTA (приём, активация) и загрузчик (счётчик
    /// попыток). Каждый из них держит свой объект хранилища, и «закэшированное»
    /// состояние одного мгновенно становится ложью для другого — а цена лжи
    /// здесь максимальная: запись поверх НОВОЙ копии (потеря активации) или
    /// «продолжение с неверного смещения» при загрузке. Чтение 80 байт из
    /// Flash дешевле любой из этих ошибок.

    bool initialized() const noexcept { return storage_ != nullptr; }

    /// Страница под запись (та, чья копия старше).
    uint32_t next_page_index() const noexcept {
        if (!has_a_) return 0u;
        if (!has_b_) return 1u;
        return (rec_a_.seq <= rec_b_.seq) ? 0u : 1u;
    }

    /// Прочитать более новую валидную запись для слота (с перечитыванием).
    /// Возврат: Ok | NotFound (обе копии пусты/испорчены/относятся к другому слоту).
    /// Актуальная запись слота: Ok | NotFound.
    Status load(uint8_t slot, SlotRecord& out) noexcept {
        if (storage_ == nullptr) return Status::Unavailable;
        refresh();

        bool found = false;
        SlotRecord best{};
        if (has_a_ && rec_a_.slot == slot) { best = rec_a_; found = true; }
        if (has_b_ && rec_b_.slot == slot) {
            if (!found || rec_b_.seq > best.seq) { best = rec_b_; found = true; }
        }
        if (!found) return Status::NotFound;
        out = best;
        return Status::Ok;
    }

    /// Записать запись: seq увеличивается автоматически (иначе копии нельзя
    /// было бы сравнивать), пишется поверх старшей по номеру страницы.
    /// Дописать новую запись. seq назначается журналом.
    Status store(SlotRecord& rec) noexcept {
        if (storage_ == nullptr) return Status::Unavailable;
        // Перед записью — перечитать: иначе seq и выбор «какую копию затирать»
        // считались бы по устаревшему состоянию.
        refresh();

        rec.seq = next_seq();
        const uint32_t index = next_page_index();
        const Status st = write_copy(index, rec);
        if (st != Status::Ok) return st;

        if (index == 0u) { rec_a_ = rec; has_a_ = true; }
        else             { rec_b_ = rec; has_b_ = true; }
        return Status::Ok;
    }

    /// Стереть обе копии (полный сброс метаданных).
    Status clear() noexcept {
        if (storage_ == nullptr) return Status::Unavailable;
        const Status st = storage_->erase(offset_, page_ * kMetaPagesPerSlot);
        if (st != Status::Ok) return st;
        has_a_ = has_b_ = false;
        rec_a_ = SlotRecord{};
        rec_b_ = SlotRecord{};
        seq_   = 0u;
        return Status::Ok;
    }

    uint32_t meta_offset() const noexcept { return offset_; }
    uint32_t page_size() const noexcept { return page_; }
    uint32_t last_seq() const noexcept { return seq_; }

private:
    void refresh() noexcept {
        SlotRecord a{}, b{};
        has_a_ = read_copy(0u, a);
        has_b_ = read_copy(1u, b);
        rec_a_ = a;
        rec_b_ = b;
    }

    uint32_t next_seq() noexcept {
        uint32_t m = seq_;
        if (has_a_ && rec_a_.seq > m) m = rec_a_.seq;
        if (has_b_ && rec_b_.seq > m) m = rec_b_.seq;
        seq_ = m + 1u;
        return seq_;
    }

    bool read_copy(uint32_t index, SlotRecord& out) noexcept {
        uint8_t buf[kSlotRecordSize]{};
        if (storage_->read(offset_ + index * page_, buf, kSlotRecordSize) != Status::Ok) {
            return false;
        }
        return decode_record(buf, out);
    }

    Status write_copy(uint32_t index, const SlotRecord& rec) noexcept {
        const uint32_t addr = offset_ + index * page_;
        Status st = storage_->erase(addr, page_);
        if (st != Status::Ok) return st;

        uint8_t buf[kSlotRecordSize]{};
        encode_record(buf, rec);
        st = storage_->write(addr, buf, kSlotRecordSize);
        if (st != Status::Ok) return st;

        // Обратная проверка: записалось ли. Именно она отличает «write вернул
        // Ok» от «в носителе лежит то, что мы записали».
        uint8_t back[kSlotRecordSize]{};
        st = storage_->read(addr, back, kSlotRecordSize);
        if (st != Status::Ok) return st;
        for (uint32_t i = 0u; i < kSlotRecordSize; ++i) {
            if (back[i] != buf[i]) return Status::Corruption;
        }
        return Status::Ok;
    }

    Storage* storage_ = nullptr;
    uint32_t offset_ = 0u;
    uint32_t page_   = 0u;

    bool       has_a_ = false;
    bool       has_b_ = false;
    SlotRecord rec_a_{};
    SlotRecord rec_b_{};
    uint32_t   seq_ = 0u;
};

// ───────────────────────── Проверка раскладки ──────────────────────────────
//
// Сервис обязан отвергнуть конфигурацию, при которой «слот перекрывает
// метаданные» или «образ не влезает в слот». Такая ошибка в настройках
// проявилась бы уничтожением уже принятых данных посреди передачи.

struct LayoutCheck {
    bool     ok         = false;
    Status   status     = Status::InvalidArg;
    uint32_t image_limit = 0u;   ///< максимальный размер образа при этой раскладке
};

inline LayoutCheck check_layout(const Storage& storage,
                               uint32_t meta_offset,
                               uint32_t meta_size,
                               const uint32_t slot_offset[2],
                               const uint32_t slot_capacity[2],
                               uint32_t meta_backup_offset = 0u,
                               uint32_t meta_backup_size = 0u) noexcept {
    LayoutCheck out{};
    const uint32_t page = storage.page_size();
    const uint32_t cap  = storage.capacity();

    if (page == 0u || cap == 0u) { out.status = Status::NotSupported; return out; }
    if ((meta_offset % page) != 0u) return out;

    const uint32_t meta_len = (meta_size == 0u) ? (page * kMetaPages) : meta_size;
    if ((meta_len % page) != 0u) return out;
    if (meta_len < kSlotRecordSize * 2u) return out;
    if (meta_offset > cap || meta_len > cap - meta_offset) return out;

    // Резервная область метаданных (если используется) проверяется теми же
    // правилами: выровнена, помещается в носитель и не пересекается ни с
    // первичной областью, ни со слотами. Журнал метаданных сам знает только
    // про primary/backup, поэтому пересечение backup со слотом иначе
    // проявилось бы стиранием образа при компакции метаданных.
    uint32_t backup_len = 0u;
    if (meta_backup_size != 0u) {
        if ((meta_backup_offset % page) != 0u) return out;
        if ((meta_backup_size % page) != 0u) return out;
        if (meta_backup_size < kSlotRecordSize * 2u) return out;
        if (meta_backup_offset > cap || meta_backup_size > cap - meta_backup_offset) {
            return out;
        }
        if (meta_backup_offset < meta_offset + meta_len &&
            meta_offset < meta_backup_offset + meta_backup_size) {
            return out;
        }
        backup_len = meta_backup_size;
    }

    for (uint32_t s = 0u; s < 2u; ++s) {
        if (slot_capacity[s] == 0u) continue;
        if ((slot_offset[s] % page) != 0u) return out;
        if (slot_offset[s] > cap) return out;
        // Ёмкость слота обязана быть кратной странице: иначе последняя
        // страница слота окажется «половинчатой», и стирание хвоста получит
        // длину, не кратную странице, — то есть отказ носителя посреди
        // передачи, когда слот уже частично стёрт.
        if ((slot_capacity[s] % page) != 0u) return out;
        // Вычитание, а не сложение: сумма смещения и ёмкости при «щедрых»
        // числах в настройке переполнила бы uint32 и проверка прошла бы,
        // пропустив слот за пределами носителя.
        if (slot_capacity[s] > (cap - slot_offset[s])) return out;
        // Перекрытие с метаданными.
        if (slot_offset[s] < meta_offset + meta_len &&
            meta_offset < slot_offset[s] + slot_capacity[s]) {
            return out;
        }
        // Перекрытие с резервной областью метаданных.
        if (backup_len != 0u &&
            slot_offset[s] < meta_backup_offset + backup_len &&
            meta_backup_offset < slot_offset[s] + slot_capacity[s]) {
            return out;
        }
        // Перекрытие слотов друг с другом.
        const uint32_t other = (s == 0u) ? 1u : 0u;
        if (slot_capacity[other] != 0u &&
            slot_offset[s] < slot_offset[other] + slot_capacity[other] &&
            slot_offset[other] < slot_offset[s] + slot_capacity[s]) {
            return out;
        }
        if (out.image_limit == 0u || slot_capacity[s] < out.image_limit) {
            out.image_limit = slot_capacity[s];
        }
    }
    if (out.image_limit == 0u) return out;

    out.ok = true;
    out.status = Status::Ok;
    return out;
}


// ───────────────── Раскладка отметки об обновлении (резервные регистры) ─────
//
// Резервные регистры (у STM32 — BKP) переживают сброс, поэтому именно туда
// пишется «шла пробная загрузка». Это нужно, чтобы после сброса посреди
// обновления было видно не только «что лежит в слоте», но и «сколько раз
// пытались загрузить» — иначе устройство, которое валится на старте новой
// прошивки, выглядело бы как исправное.
constexpr uint16_t kNoteIdxMagic    = 0u;   ///< признак «регистры наши»
constexpr uint16_t kNoteIdxState    = 1u;   ///< состояние слота
constexpr uint16_t kNoteIdxAttempts = 2u;   ///< попыток загрузки
constexpr uint16_t kNoteIdxSlot     = 3u;   ///< слот
constexpr uint16_t kNoteCount       = 4u;   ///< сколько регистров нужно

/// 'O','T' — признак, что отметка принадлежит OTA.
constexpr uint16_t kNoteMagic = 0x4F54u;

/// Бит в регистре состояния отметки: попытку этой загрузки уже учёл
/// загрузчик. Сервис OTA, увидев его в boot_check(), не увеличивает счётчик
/// повторно (иначе одна загрузка считалась бы дважды). Пока загрузка остаётся
/// пробной, сервис сохраняет бит при перезаписи отметки, чтобы повторный
/// boot_check() в той же загрузке не начислил попытку снова.
constexpr uint16_t kNoteFlagLoaderCounted = 0x8000u;

// ─────────── Политика загрузки: ОДНО место на приложение и загрузчик ─────────
//
// Пробные загрузки, активация, подтверждение, откат и «слот негоден» — это
// правила, которые обязаны совпадать у сервиса OTA (он принимает образ и
// оставляет метки) и у загрузчика (он по этим меткам решает, кого грузить).
// Разошедшись, они дают самый неприятный класс дефектов: устройство грузит не
// тот слот или не считает попытки, и выглядит это как «железо глючит».
//
// Поэтому правила живут здесь — маленькими функциями над записью слота, без
// ввода-вывода, — а и сервис, и загрузчик вызывают их. Ввод-вывод (чтение и
// запись записей) — SlotStore ниже: он тоже общий, но загрузчику из него нужен
// минимум, поэтому сервис OTA и загрузчик не тянут код друг друга.

/// Слот, который следует грузить (по записям двух слотов).
///
/// Приоритет: явно активированный слот важнее всего (это просьба хоста),
/// затем подтверждённый (Running — он уже работал), затем проверенный.
/// Слот, из которого работаем СЕЙЧАС (`current_slot`), при равных состояниях
/// предпочтительнее: его счётчик попыток относится к нему, а не к соседу.
inline int boot_rank(const SlotRecord& rec) noexcept {
    switch (static_cast<proto::State>(rec.state)) {
        case proto::State::Activated: return 3;
        case proto::State::Running:   return 2;
        case proto::State::Verified:  return 1;
        default:                      return 0;   // грузить нечего
    }
}

/// Годен ли слот к загрузке по своей записи (без проверки образа).
inline bool record_loadable(const SlotRecord& rec) noexcept {
    return proto::state_is_loadable(static_cast<proto::State>(rec.state));
}

/// Отметить слот активированным: «грузить при следующей загрузке».
inline void record_mark_activated(SlotRecord& rec) noexcept {
    rec.state         = static_cast<uint8_t>(proto::State::Activated);
    rec.boot_attempts = 0u;
    rec.flags        |= kRecFlagTrial;
}

/// Снять активацию, оставив образ годным (его можно активировать снова).
inline void record_mark_verified(SlotRecord& rec) noexcept {
    rec.state         = static_cast<uint8_t>(proto::State::Verified);
    rec.boot_attempts = 0u;
    rec.flags        &= ~kRecFlagTrial;
}

/// Подтверждение работы: прошивка запустилась и живёт.
inline void record_mark_running(SlotRecord& rec) noexcept {
    rec.state         = static_cast<uint8_t>(proto::State::Running);
    rec.boot_attempts = 0u;
    rec.flags        &= ~kRecFlagTrial;
}

/// Слот негоден (провал проверки, порча образа, отказ стирания): грузить его
/// нельзя, и метка обязана это говорить.
inline void record_mark_failed(SlotRecord& rec, uint16_t detail = 0u) noexcept {
    rec.state         = static_cast<uint8_t>(proto::State::Failed);
    rec.boot_attempts = 0u;
    rec.flags         = 0u;
    rec.reserved0     = static_cast<uint8_t>(detail & 0xFFu);
}

/// Учесть попытку пробной загрузки.
///
/// max_attempts == 0 — без ограничения (счётчик растёт, исчерпание не
/// наступает); это единая семантика для загрузчика и сервиса OTA.
///
/// Возврат: true — слот исчерпал разрешённые попытки, и приложение (или
/// загрузчик) обязано вернуться к прежнему слоту. Это и есть защита от
/// «кирпича»: прошивка, падающая на старте, не может перезагружаться вечно.
inline bool record_take_trial(SlotRecord& rec, uint32_t max_attempts) noexcept {
    const uint32_t attempts = rec.boot_attempts + 1u;
    rec.boot_attempts = attempts;
    rec.flags |= kRecFlagTrial;
    return (max_attempts != 0u) && (attempts > max_attempts);
}

/// Хранилище записей состояния: ДВА слота, у каждого своя пара страниц.
///
/// Один объект на все нужды: сервис OTA читает и пишет метки приёма, загрузчик —
/// только читает и правит счётчики загрузки. Логика адресации страниц (две на
/// слот) живёт здесь, а не повторяется в каждом вызывающем.
/// Журнал метаданных в ОДНОМ стираемом секторе.
///
/// Зачем: на F4 метаданные — 80-байтные записи, а минимальный стираемый
/// сектор — 16/64/128 КБ. Хранить «две копии на слот по фиксированным
/// страницам» значит требовать 4 страницы и стирать целый сектор на каждое
/// обновление. Журнал вместо этого:
///   * дописывает запись в ещё стёртое место (1 -> 0 биты, без erase);
///   * при переполнении сектора делает компакцию: стирает ТОЛЬКО этот сектор
///     и переносит по одной актуальной записи на слот;
///   * при обрыве питания на append предыдущая запись остаётся целой.
///
/// Сектор метаданных физически отделён от загрузчика: компакция не может
/// стереть код загрузчика.
#ifndef MCFRAME_META_BACKUP
#define MCFRAME_META_BACKUP 0
#endif

class MetaJournal {
public:
    MetaJournal() noexcept = default;

    /// init(..., backup_offset, backup_size): backup — второй независимый
    /// стираемый регион. Перед компакцией туда пишется снимок актуальных
    /// записей, поэтому обрыв питания между erase и rewrite primary не теряет
    /// метаданные. backup_size == 0 — режим без backup (старые раскладки).
    Status init(Storage* storage, uint32_t offset, uint32_t size,
                uint32_t backup_offset = 0u,
                uint32_t backup_size = 0u) noexcept {
        if (storage == nullptr) return Status::InvalidArg;
        const uint32_t page = storage->page_size();
        if (page == 0u) return Status::NotSupported;
        if ((offset % page) != 0u || (size % page) != 0u) return Status::InvalidArg;
        if (size < kSlotRecordSize * 2u) return Status::InvalidArg;
        if (offset > storage->capacity() ||
            size > storage->capacity() - offset) {
            return Status::InvalidArg;
        }
#if MCFRAME_META_BACKUP
        if (backup_size != 0u) {
            if ((backup_offset % page) != 0u || (backup_size % page) != 0u ||
                backup_size < kSlotRecordSize * 2u ||
                backup_offset > storage->capacity() ||
                backup_size > storage->capacity() - backup_offset) {
                return Status::InvalidArg;
            }
            // Регионы обязаны быть независимы: иначе backup стирает primary.
            if (offset < backup_offset + backup_size &&
                backup_offset < offset + size) {
                return Status::InvalidArg;
            }
        }
#else
        (void)backup_offset; (void)backup_size;
        backup_offset = 0u; backup_size = 0u;
#endif
        storage_ = storage;
        offset_  = offset;
        size_    = size;
        backup_offset_ = backup_offset;
        backup_size_   = backup_size;
        return scan();
    }

    bool initialized() const noexcept { return storage_ != nullptr; }
    uint32_t meta_offset() const noexcept { return offset_; }
    uint32_t meta_size() const noexcept { return size_; }
    uint32_t backup_offset() const noexcept { return backup_offset_; }
    uint32_t backup_size() const noexcept { return backup_size_; }
    uint32_t last_seq() const noexcept { return seq_; }

    Status load(uint8_t slot, SlotRecord& out) noexcept {
        if (storage_ == nullptr) return Status::Unavailable;
        if (slot > 1u) return Status::InvalidArg;
        const Status st = scan();
        if (st != Status::Ok) return st;
        if (!has_[slot]) return Status::NotFound;
        out = latest_[slot];
        return Status::Ok;
    }

    Status store(SlotRecord& rec) noexcept {
        if (storage_ == nullptr) return Status::Unavailable;
        if (rec.slot > 1u) return Status::InvalidArg;

        Status st = scan();
        if (st != Status::Ok) return st;

        if (dirty_ || used_ + kSlotRecordSize > size_) {
            st = compact();
            if (st != Status::Ok) return st;
            st = scan();
            if (st != Status::Ok) return st;
        }

        rec.seq = seq_ + 1u;
        uint8_t buf[kSlotRecordSize]{};
        encode_record(buf, rec);
        st = storage_->write(offset_ + used_, buf, kSlotRecordSize);
        if (st != Status::Ok) return st;
        used_ += kSlotRecordSize;
        seq_ = rec.seq;
        latest_[rec.slot] = rec;
        has_[rec.slot] = true;
        return Status::Ok;
    }

    Status clear() noexcept {
        if (storage_ == nullptr) return Status::Unavailable;
        Status st = storage_->erase(offset_, size_);
        if (st != Status::Ok) return st;
#if MCFRAME_META_BACKUP
        if (backup_size_ != 0u) {
            st = storage_->erase(backup_offset_, backup_size_);
            if (st != Status::Ok) return st;
        }
#endif
        used_ = 0u; seq_ = 0u; dirty_ = false;
        backup_needed_ = false;
        has_[0] = has_[1] = false;
        latest_[0] = latest_[1] = SlotRecord{};
        return Status::Ok;
    }

private:
    static Status scan_region(Storage* storage, uint32_t offset, uint32_t size,
                              SlotRecord* latest, bool* has,
                              uint32_t& used, uint32_t& seq,
                              bool& dirty) noexcept {
        used = 0u; seq = 0u; dirty = false;
        has[0] = has[1] = false;
        latest[0] = latest[1] = SlotRecord{};

        for (uint32_t pos = 0u; pos + kSlotRecordSize <= size;
             pos += kSlotRecordSize) {
            uint8_t buf[kSlotRecordSize]{};
            const Status st = storage->read(offset + pos, buf, sizeof(buf));
            if (st != Status::Ok) return st;

            if (proto::get_u32(buf) == 0xFFFFFFFFu) {
                used = pos;
                return Status::Ok;
            }

            SlotRecord r{};
            if (!decode_record(buf, r) || r.slot > 1u) {
                dirty = true;
                used = pos;
                return Status::Ok;
            }

            if (r.seq > seq) seq = r.seq;
            if (!has[r.slot] || r.seq > latest[r.slot].seq) {
                latest[r.slot] = r;
                has[r.slot] = true;
            }
            used = pos + kSlotRecordSize;
        }
        return Status::Ok;
    }

    /// Регион действительно стёрт: каждое слово читается как 0xFF.
    /// Нужен после erase(), чтобы не писать поверх «недостёртых» данных
    /// и не потерять backup из-за молчаливого сбоя стирания.
    static bool region_erased(Storage* storage, uint32_t offset,
                              uint32_t size) noexcept {
        uint8_t buf[64]{};
        for (uint32_t pos = 0u; pos < size;) {
            const uint32_t chunk = (size - pos < sizeof(buf))
                                       ? (size - pos) : sizeof(buf);
            if (storage->read(offset + pos, buf, chunk) != Status::Ok) return false;
            for (uint32_t i = 0u; i < chunk; ++i) {
                if (buf[i] != 0xFFu) return false;
            }
            pos += chunk;
        }
        return true;
    }

    /// В регионе записаны ровно ожидаемые записи (по одной на слот) и нет
    /// мусора. Чтение после записи — единственный способ убедиться, что
    /// primary действительно готов, прежде чем стирать backup.
    static bool region_matches(Storage* storage, uint32_t offset, uint32_t size,
                               const SlotRecord* keep,
                               const bool* keep_has) noexcept {
        SlotRecord l[2]{};
        bool h[2] = {false, false};
        uint32_t used = 0u, seq = 0u;
        bool dirty = false;
        if (scan_region(storage, offset, size, l, h, used, seq, dirty) != Status::Ok) {
            return false;
        }
        if (dirty) return false;
        for (uint8_t s = 0u; s < 2u; ++s) {
            if (h[s] != keep_has[s]) return false;
            if (!keep_has[s]) continue;
            uint8_t a[kSlotRecordSize]{};
            uint8_t b[kSlotRecordSize]{};
            encode_record(a, keep[s]);
            encode_record(b, l[s]);
            for (uint32_t i = 0u; i < kSlotRecordSize; ++i) {
                if (a[i] != b[i]) return false;
            }
        }
        return true;
    }

    Status scan() noexcept {
        uint32_t pused = 0u, pseq = 0u;
        bool pdirty = false;
        SlotRecord pl[2]{};
        bool ph[2] = {false, false};
        Status st = scan_region(storage_, offset_, size_, pl, ph, pused, pseq, pdirty);
        if (st != Status::Ok) return st;

        latest_[0] = pl[0]; latest_[1] = pl[1];
        has_[0] = ph[0]; has_[1] = ph[1];
        used_ = pused; seq_ = pseq; dirty_ = pdirty;
        backup_needed_ = false;

        // Backup — снимок компакции, но он может быть устаревшим (очистка
        // после компакции могла не пройти). Поэтому выбираем не «регион
        // целиком», а самую свежую запись каждого слота по seq: новые
        // валидные записи primary не должны теряться из-за старого backup,
        // а записи, оставшиеся только в backup, не должны теряться при
        // повреждении primary.
#if MCFRAME_META_BACKUP
        if (backup_size_ != 0u) {
            uint32_t bused = 0u, bseq = 0u;
            bool bdirty = false;
            SlotRecord bl[2]{};
            bool bh[2] = {false, false};
            st = scan_region(storage_, backup_offset_, backup_size_,
                             bl, bh, bused, bseq, bdirty);
            if (st != Status::Ok) return st;
            if (bseq > seq_) seq_ = bseq;
            // Есть ли запись, которой в primary нет: такую backup обязан
            // сохранить до успешной записи primary.
            for (uint8_t s = 0u; s < 2u; ++s) {
                if (!bh[s]) continue;
                if (!ph[s] || bl[s].seq > pl[s].seq) {
                    latest_[s] = bl[s];
                    has_[s] = true;
                    backup_needed_ = true;
                }
            }
            if (pdirty || backup_needed_) dirty_ = true;
            (void)bused; (void)bdirty;
        }
#endif
        return Status::Ok;
    }

    Status write_snapshot(Storage* storage, uint32_t offset, uint32_t size,
                          const SlotRecord* keep, const bool* keep_has) noexcept {
        Status st = storage->erase(offset, size);
        if (st != Status::Ok) return st;
        if (!region_erased(storage, offset, size)) return Status::Corruption;
        uint32_t pos = 0u;
        for (uint8_t s = 0u; s < 2u; ++s) {
            if (!keep_has[s]) continue;
            if (pos + kSlotRecordSize > size) return Status::NoMemory;
            uint8_t buf[kSlotRecordSize]{};
            encode_record(buf, keep[s]);
            st = storage->write(offset + pos, buf, kSlotRecordSize);
            if (st != Status::Ok) return st;
            pos += kSlotRecordSize;
        }
        if (!region_matches(storage, offset, size, keep, keep_has)) {
            return Status::Corruption;
        }
        return Status::Ok;
    }

    Status compact() noexcept {
        SlotRecord keep[2]{};
        bool keep_has[2] = { has_[0], has_[1] };
        keep[0] = latest_[0];
        keep[1] = latest_[1];

        // Сначала backup. Если запись backup не удалась, primary ещё цел —
        // стирать его нельзя. Исключение — когда часть актуальных записей
        // есть ТОЛЬКО в backup: перезапись backup до primary уничтожила бы
        // единственную копию, поэтому primary строится напрямую, а backup
        // стирается только после его успешной записи.
#if MCFRAME_META_BACKUP
        if (backup_size_ != 0u && !backup_needed_) {
            const Status b = write_snapshot(storage_, backup_offset_, backup_size_,
                                            keep, keep_has);
            if (b != Status::Ok) return b;
        }
#endif

        const Status st = storage_->erase(offset_, size_);
        if (st != Status::Ok) return st;
        if (!region_erased(storage_, offset_, size_)) return Status::Corruption;

        used_ = 0u;
        seq_ = 0u;
        dirty_ = false;
        has_[0] = has_[1] = false;
        latest_[0] = latest_[1] = SlotRecord{};

        for (uint8_t s = 0u; s < 2u; ++s) {
            if (!keep_has[s]) continue;
            uint8_t buf[kSlotRecordSize]{};
            encode_record(buf, keep[s]);
            const Status w = storage_->write(offset_ + used_, buf, kSlotRecordSize);
            if (w != Status::Ok) return w;
            used_ += kSlotRecordSize;
            if (keep[s].seq > seq_) seq_ = keep[s].seq;
            latest_[s] = keep[s];
            has_[s] = true;
        }

        // Primary записан; убеждаемся чтением, что он готов, и только потом
        // стираем backup. Если проверка не прошла, backup остаётся единственной
        // целой копией и будет выбран при следующем scan().
        if (!region_matches(storage_, offset_, size_, keep, keep_has)) {
            return Status::Corruption;
        }

        // Primary проверен; backup больше не нужен. Ошибку очистки игнорируем:
        // данные уже надёжно в primary, а старый backup будет перезаписан.
#if MCFRAME_META_BACKUP
        if (backup_size_ != 0u) {
            (void)storage_->erase(backup_offset_, backup_size_);
        }
#endif
        backup_needed_ = false;
        return Status::Ok;
    }

    Storage*   storage_ = nullptr;
    uint32_t   offset_ = 0u;
    uint32_t   size_ = 0u;
    uint32_t   backup_offset_ = 0u;
    uint32_t   backup_size_ = 0u;
    uint32_t   used_ = 0u;
    uint32_t   seq_ = 0u;
    bool       dirty_ = false;
    bool       backup_needed_ = false;
    bool       has_[2] = {false, false};
    SlotRecord latest_[2]{};
};

class SlotStore {
public:
    SlotStore() noexcept = default;

    Status init(Storage* storage, uint32_t meta_offset,
                uint32_t meta_size = 0u,
                uint32_t backup_offset = 0u,
                uint32_t backup_size = 0u) noexcept {
        if (storage == nullptr) return Status::InvalidArg;
        const uint32_t page = storage->page_size();
        if (page == 0u) return Status::NotSupported;
        if (meta_size == 0u) meta_size = page * kMetaPages;
        return journal_.init(storage, meta_offset, meta_size,
                             backup_offset, backup_size);
    }

    bool initialized() const noexcept { return journal_.initialized(); }
    uint32_t meta_offset() const noexcept { return journal_.meta_offset(); }
    uint32_t meta_size() const noexcept { return journal_.meta_size(); }
    uint32_t backup_offset() const noexcept { return journal_.backup_offset(); }
    uint32_t backup_size() const noexcept { return journal_.backup_size(); }
    uint32_t last_seq() const noexcept { return journal_.last_seq(); }

    Status load(uint8_t slot, SlotRecord& out) noexcept {
        return journal_.load(slot, out);
    }

    Status store(uint8_t slot, const SlotRecord& rec) noexcept {
        if (slot > 1u) return Status::InvalidArg;
        SlotRecord copy = rec;
        copy.slot = slot;
        return journal_.store(copy);
    }

    Status invalidate(uint8_t slot, uint16_t detail = 0u) noexcept {
        if (slot > 1u) return Status::InvalidArg;

        SlotRecord rec{};
        if (load(slot, rec) != Status::Ok) {
            rec = SlotRecord{};
            rec.slot = slot;
        }
        record_mark_failed(rec, detail);
        return store(slot, rec);
    }

    uint8_t pick(uint8_t current_slot, SlotRecord& out) noexcept {
        uint8_t best = 0xFFu;
        int best_rank = 0;
        for (uint8_t s = 0u; s < 2u; ++s) {
            SlotRecord rec{};
            if (load(s, rec) != Status::Ok) continue;
            if (!record_loadable(rec)) continue;
            int rank = boot_rank(rec);
            if (s == current_slot) rank += 1;
            if (rank > best_rank) { best_rank = rank; best = s; out = rec; }
        }
        return best;
    }

private:
    MetaJournal journal_{};
};
} // namespace embed::ota
