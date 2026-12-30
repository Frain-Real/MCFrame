// os/boot/boot_layout.hpp
#pragma once
// ---------------------------------------------------------------------------
// РАСКЛАДКА FLASH ДЛЯ СХЕМЫ «ЗАГРУЗЧИК + ДВА СЛОТА».
//
// ОДИН заголовок на два независимо собираемых образа — загрузчик и
// приложение. Так сделано намеренно: адреса слотов и области метаданных
// обязаны СОВПАДАТЬ у обоих, и «поправил в одном месте, забыл в другом» здесь
// означало бы, что загрузчик ищет образ не там, где его положили, или, что
// хуже, стирает область метаданных при записи слота.
//
// ───────────────────────────── СХЕМА STM32F103RB ────────────────────────────
//
//   0x08000000 ┌────────────────────────────┐
//              │ загрузчик (boot)           │  20 КБ: проверяет образ, считает
//              │                            │  попытки загрузки, передаёт
//   0x08005000 ├────────────────────────────┤  управление
//              │ слот A (app)               │  52 КБ: работающая прошивка
//              │                            │  (она же принимает обновление)
//   0x08012000 ├────────────────────────────┤
//              │ слот B (app)               │  52 КБ: сюда принимается новая
//              │                            │
//   0x0801F000 ├────────────────────────────┤
//              │ метаданные OTA             │  2 КБ: две копии записи на слот
//   0x0801F800 ├────────────────────────────┤
//              │ резерв метаданных          │  2 КБ
//   0x08020000 └────────────────────────────┘  128 КБ из 128 КБ
//
// Почему именно так:
//   * загрузчик занимает ПЕРВЫЕ килобайты: после сброса ядро всегда начинает
//     с 0x08000000, и «прыгать» на него не нужно ничем;
//   * слоты идут подряд и каждый начинается со страницы (1 КБ у STM32F1):
//     стирание идёт страницами, поэтому слот, начинающийся с середины
//     страницы, стереть нельзя;
//   * метаданные — в КОНЦЕ, чтобы стирание хвоста слота по ошибке не попало в
//     записи состояния (и наоборот: стирание записи не тронуло образ);
//
// РАЗМЕРЫ ЗАВИСЯТ ОТ ПРИЛОЖЕНИЯ И ИЗМЕРЕНЫ, А НЕ ВЗЯТЫ «НА ГЛАЗ»
//   * загрузчик с backup метаданных (с -Oz) — ≈13.6 КБ (отведено 20 КБ);
//   * приложение F1 slot собирается с -Oz; полная «витрина» примера в слот
//     не влезает — демонстрации выключаются (см. MCFRAME_APP_MINIMAL).
// Приложение, которому не хватает слота, надо уменьшать, а не двигать адреса
// наугад: раскладка обязана оставаться кратной странице, а слоты — не
// пересекаться.
// ---------------------------------------------------------------------------

#include "../common.hpp"

namespace embed::boot {

/// Пересекаются ли полуинтервалы [a0,a1) и [b0,b1).
constexpr bool overlaps(uint32_t a0, uint32_t a1, uint32_t b0, uint32_t b1) noexcept {
    return (a0 < b1) && (b0 < a1);
}

/// Раскладка образов в носителе.
struct Layout {
    /// Смещение и размер загрузчика (от начала носителя).
    uint32_t boot_offset = 0u;
    uint32_t boot_size   = 0u;

    /// Смещения и ёмкости слотов приложения.
    uint32_t slot_offset[2] = {0u, 0u};
    uint32_t slot_size[2]   = {0u, 0u};

    /// Область метаданных OTA (записи состояния слотов).
    uint32_t meta_offset = 0u;
    /// Сколько байт она занимает (журнал/резерв).
    uint32_t meta_size   = 0u;

    /// Резервная область meta. 0 — backup не используется.
    uint32_t meta_backup_offset = 0u;
    uint32_t meta_backup_size   = 0u;

    /// Пригодна ли раскладка для работы (проверяется загрузчиком при старте).
    ///
    /// Проверяются ровно те ошибки, которые иначе проявились бы посреди
    /// обновления: слот, налезающий на загрузчик (стирание себя), слоты друг
    /// на друге и метаданные внутри слота (стирание записи состояния вместе с
    /// образом).
    constexpr bool valid() const noexcept {
        if (boot_size == 0u || meta_size == 0u) return false;
        if (slot_size[0] == 0u || slot_size[1] == 0u) return false;
        if (slot_offset[0] < (boot_offset + boot_size)) return false;
        if (slot_offset[1] < (slot_offset[0] + slot_size[0])) return false;

        const uint32_t meta_end = meta_offset + meta_size;
        if (overlaps(meta_offset, meta_end, boot_offset, boot_offset + boot_size)) {
            return false;
        }
        for (uint8_t s = 0u; s < 2u; ++s) {
            if (overlaps(meta_offset, meta_end, slot_offset[s],
                         slot_offset[s] + slot_size[s])) {
                return false;
            }
        }
        if (meta_backup_size != 0u) {
            const uint32_t b_end = meta_backup_offset + meta_backup_size;
            if (overlaps(meta_backup_offset, b_end, meta_offset, meta_end)) return false;
            if (overlaps(meta_backup_offset, b_end, boot_offset,
                         boot_offset + boot_size)) return false;
            for (uint8_t s = 0u; s < 2u; ++s) {
                if (overlaps(meta_backup_offset, b_end, slot_offset[s],
                             slot_offset[s] + slot_size[s])) return false;
            }
        }
        return true;
    }

    /// Какой слот соответствует адресу (для приложения: по своему VTOR).
    constexpr uint8_t slot_of(uint32_t offset) const noexcept {
        for (uint8_t s = 0u; s < 2u; ++s) {
            if (slot_size[s] == 0u) continue;
            if (offset >= slot_offset[s] && offset < (slot_offset[s] + slot_size[s])) {
                return s;
            }
        }
        return kNoSlot;
    }

    /// Адрес слота в адресном пространстве носителя, если он есть.
    constexpr bool slot_address(uint8_t slot, uint32_t& out) const noexcept {
        if (slot > 1u || slot_size[slot] == 0u) return false;
        out = slot_offset[slot];
        return true;
    }

    /// Слот «нет» (ни один не подошёл).
    static constexpr uint8_t kNoSlot = 0xFFu;
};

#ifndef MCFRAME_META_BACKUP
#define MCFRAME_META_BACKUP 0
#endif

/// Раскладка платы STM32F103RB (128 КБ Flash) из схемы выше.
inline constexpr Layout kStm32F103Rb = {
    /* boot_offset */ 0u,
    /* boot_size   */ 20u * 1024u,
    /* slot_offset */ {20u * 1024u, 72u * 1024u},
    /* slot_size   */ {52u * 1024u, 52u * 1024u},
    /* meta_offset */ 124u * 1024u,
    /* meta_size   */ 2u * 1024u,
#if MCFRAME_META_BACKUP
    /* meta_backup_offset */ 126u * 1024u,
    /* meta_backup_size   */ 2u * 1024u,
#else
    /* meta_backup_offset */ 0u,
    /* meta_backup_size   */ 0u,
#endif
};

/// Раскладка для стенда: та же арифметика, но «Flash» — модель носителя на
/// хосте. Отдельная константа, а не «та же самая»: на хосте размеры можно
/// уменьшить, чтобы тесты были быстрее, и важно, что это ЯВНОЕ решение.
inline constexpr Layout kMockStand = kStm32F103Rb;

// ─────────────────────────── Раскладка СБОРКИ ──────────────────────────────
//
// Числа приходят из CMake (cmake/firmware_layout.cmake) — из ОДНОГО места,
// откуда их же получает линкер. Загрузчик, приложение и линкер обязаны видеть
// одни и те же адреса: иначе загрузчик стирает слот, в котором лежит код
// приложения (или наоборот), и «странная ошибка» стоит прошивки.
//
// Без -D (например при чтении этого файла вне сборки) берётся схема для
// STM32F103RB из константы выше.

#ifndef MCFRAME_FLASH_BOOT_SIZE
#define MCFRAME_FLASH_BOOT_SIZE   (20u * 1024u)
#endif
#ifndef MCFRAME_FLASH_SLOT_SIZE
#define MCFRAME_FLASH_SLOT_SIZE   (52u * 1024u)
#endif
#ifndef MCFRAME_FLASH_SLOT1_SIZE
#define MCFRAME_FLASH_SLOT1_SIZE  MCFRAME_FLASH_SLOT_SIZE
#endif
#ifndef MCFRAME_FLASH_SLOT0_OFFSET
#define MCFRAME_FLASH_SLOT0_OFFSET (20u * 1024u)
#endif
#ifndef MCFRAME_FLASH_SLOT1_OFFSET
#define MCFRAME_FLASH_SLOT1_OFFSET (72u * 1024u)
#endif
#ifndef MCFRAME_FLASH_META_OFFSET
#define MCFRAME_FLASH_META_OFFSET (124u * 1024u)
#endif
#ifndef MCFRAME_FLASH_META_SIZE
#define MCFRAME_FLASH_META_SIZE   (2u * 1024u)
#endif
#ifndef MCFRAME_FLASH_META_BACKUP_OFFSET
#if MCFRAME_META_BACKUP
#define MCFRAME_FLASH_META_BACKUP_OFFSET (126u * 1024u)
#else
#define MCFRAME_FLASH_META_BACKUP_OFFSET 0u
#endif
#endif
#ifndef MCFRAME_FLASH_META_BACKUP_SIZE
#if MCFRAME_META_BACKUP
#define MCFRAME_FLASH_META_BACKUP_SIZE (2u * 1024u)
#else
#define MCFRAME_FLASH_META_BACKUP_SIZE 0u
#endif
#endif

/// Раскладка текущей сборки (совпадает с линкером и с загрузчиком).
inline constexpr Layout kBoard = {
    /* boot_offset */ 0u,
    /* boot_size   */ static_cast<uint32_t>(MCFRAME_FLASH_BOOT_SIZE),
    /* slot_offset */ {static_cast<uint32_t>(MCFRAME_FLASH_SLOT0_OFFSET),
                       static_cast<uint32_t>(MCFRAME_FLASH_SLOT1_OFFSET)},
    /* slot_size   */ {static_cast<uint32_t>(MCFRAME_FLASH_SLOT_SIZE),
                       static_cast<uint32_t>(MCFRAME_FLASH_SLOT1_SIZE)},
    /* meta_offset */ static_cast<uint32_t>(MCFRAME_FLASH_META_OFFSET),
    /* meta_size   */ static_cast<uint32_t>(MCFRAME_FLASH_META_SIZE),
    /* meta_backup_offset */ static_cast<uint32_t>(MCFRAME_FLASH_META_BACKUP_OFFSET),
    /* meta_backup_size   */ static_cast<uint32_t>(MCFRAME_FLASH_META_BACKUP_SIZE),
};

static_assert(kBoard.valid(), "раскладка сборки непригодна: слоты/метаданные пересекаются");

// ─────────────────────── Версия/метка раскладки образов ─────────────────────
//
// F4-РАСКЛАДКА МЕНЯЛАСЬ НЕСОВМЕСТИМО: старый загрузчик жил в 16 КБ и хранил
// метаданные OTA по смещению 0x4000 (сектор 1), а новый занимает 32 КБ
// (секторы 0–1) и перенёс метаданные в 0xC0000 (сектор 10), слот A — в 0x10000.
// Частичное обновление недопустимо:
//   * СТАРОЕ приложение под НОВЫМ загрузчиком пишет метаданные по 0x4000 —
//     прямо в сектор 1 нового 32-КБ загрузчика — и стирает половину его кода;
//   * НОВОЕ приложение под СТАРЫМ загрузчиком не видит метаданные по 0xC0000:
//     OTA и откат молча не работают.
// Поэтому загрузчик и приложение ОБЯЗАНЫ прошиваться ВМЕСТЕ, а каждая
// сборка несёт в образе метку kImageLayoutTag (магия + версия + хеш геометрии
// Layout). Загрузчик ищет метку в образе слота и отказывается грузить образ с
// чужой меткой; приложение сверяет метку в области загрузчика и при
// несовпадении не включает OTA (см. fill_ota_config/confirm_self). Старый
// образ метки не содержит вовсе, поэтому смешанная пара отвергается.
//
// ВАЖНО: при любом несовместимом изменении раскладки (boot/slot/meta/NVS)
// увеличивайте kLayoutTagVersion. Хеш геометрии ловит и несовпадение адресов,
// и версия — явный сигнал «образы должны меняться вместе».
inline constexpr uint64_t kLayoutTagMagic = 0x4D43464C4C41594FULL;
#ifndef MCFRAME_FLASH_LAYOUT_VERSION
#define MCFRAME_FLASH_LAYOUT_VERSION 2u
#endif
inline constexpr uint32_t kLayoutTagVersion =
    static_cast<uint32_t>(MCFRAME_FLASH_LAYOUT_VERSION);

/// Метка раскладки, вшитая в образ загрузчика и приложения (.rodata).
/// Магия + версия + хеш геометрии: старого образа здесь просто нет.
struct LayoutTag {
    uint64_t magic;
    uint32_t version;
    uint32_t layout_hash;
};

constexpr uint32_t layout_hash_mix(uint32_t h, uint32_t value) noexcept {
    for (uint32_t i = 0u; i < 4u; ++i) {
        h ^= (value >> (i * 8u)) & 0xFFu;
        h *= 16777619u;
    }
    return h;
}

/// Хеш геометрии раскладки (FNV-1a): ни один адрес/размер не должен
/// совпасть при несовместимой раскладке.
constexpr uint32_t layout_geometry_hash(const Layout& l) noexcept {
    uint32_t h = 2166136261u;
    h = layout_hash_mix(h, l.boot_offset);
    h = layout_hash_mix(h, l.boot_size);
    h = layout_hash_mix(h, l.slot_offset[0]);
    h = layout_hash_mix(h, l.slot_offset[1]);
    h = layout_hash_mix(h, l.slot_size[0]);
    h = layout_hash_mix(h, l.slot_size[1]);
    h = layout_hash_mix(h, l.meta_offset);
    h = layout_hash_mix(h, l.meta_size);
    h = layout_hash_mix(h, l.meta_backup_offset);
    h = layout_hash_mix(h, l.meta_backup_size);
    return h;
}

constexpr LayoutTag layout_tag_for(const Layout& l) noexcept {
    return LayoutTag{kLayoutTagMagic, kLayoutTagVersion, layout_geometry_hash(l)};
}

constexpr bool layout_tag_matches(const LayoutTag& tag, const Layout& l) noexcept {
    const LayoutTag expected = layout_tag_for(l);
    return tag.magic == expected.magic && tag.version == expected.version &&
           tag.layout_hash == expected.layout_hash;
}

/// Метка ТЕКУЩЕГО образа. Линкер обязан сохранить её в образе (на неё есть
/// ссылка из boot.cpp, см. image_layout_tag()). Загрузчик ищет такую же метку
/// в образе слота, приложение — в образе загрузчика.
__attribute__((used)) inline constexpr LayoutTag kImageLayoutTag = layout_tag_for(kBoard);


} // namespace embed::boot
