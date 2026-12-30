/*
 * The little filesystem
 *
 * Copyright (c) 2022, The littlefs authors.
 * Copyright (c) 2017, Arm Limited. All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef LFS_H
#define LFS_H

#include "lfs_util.h"

#ifdef __cplusplus
extern "C"
{
#endif


// LFS_VERSION / LFS_DISK_VERSION: major (high 16 бит) + minor (low 16 бит).
#define LFS_VERSION 0x0002000b
#define LFS_VERSION_MAJOR (0xffff & (LFS_VERSION >> 16))
#define LFS_VERSION_MINOR (0xffff & (LFS_VERSION >>  0))

#define LFS_DISK_VERSION 0x00020001
#define LFS_DISK_VERSION_MAJOR (0xffff & (LFS_DISK_VERSION >> 16))
#define LFS_DISK_VERSION_MINOR (0xffff & (LFS_DISK_VERSION >>  0))


typedef uint32_t lfs_size_t;
typedef uint32_t lfs_off_t;

typedef int32_t  lfs_ssize_t;
typedef int32_t  lfs_soff_t;

typedef uint32_t lfs_block_t;

// LFS_NAME_MAX (<= 1022) хранится в superblock и общий для всех драйверов.
#ifndef LFS_NAME_MAX
#define LFS_NAME_MAX 255
#endif

// LFS_FILE_MAX (<= 2147483647) в superblock; общий для драйверов.
#ifndef LFS_FILE_MAX
#define LFS_FILE_MAX 2147483647
#endif

// LFS_ATTR_MAX (<= 1022) в superblock; общий для драйверов.
#ifndef LFS_ATTR_MAX
#define LFS_ATTR_MAX 1022
#endif

// Отрицательные коды ошибок (положительные — размеры и позиции).
enum lfs_error {
    LFS_ERR_OK          = 0,    // No error
    LFS_ERR_IO          = -5,   // Error during device operation
    LFS_ERR_CORRUPT     = -84,  // Corrupted
    LFS_ERR_NOENT       = -2,   // No directory entry
    LFS_ERR_EXIST       = -17,  // Entry already exists
    LFS_ERR_NOTDIR      = -20,  // Entry is not a dir
    LFS_ERR_ISDIR       = -21,  // Entry is a dir
    LFS_ERR_NOTEMPTY    = -39,  // Dir is not empty
    LFS_ERR_BADF        = -9,   // Bad file number
    LFS_ERR_FBIG        = -27,  // File too large
    LFS_ERR_INVAL       = -22,  // Invalid parameter
    LFS_ERR_NOSPC       = -28,  // No space left on device
    LFS_ERR_NOMEM       = -12,  // No more memory available
    LFS_ERR_NOATTR      = -61,  // No data/attr available
    LFS_ERR_NAMETOOLONG = -36,  // File name too long
};

// File types
enum lfs_type {
    LFS_TYPE_REG            = 0x001,
    LFS_TYPE_DIR            = 0x002,

    LFS_TYPE_SPLICE         = 0x400,
    LFS_TYPE_NAME           = 0x000,
    LFS_TYPE_STRUCT         = 0x200,
    LFS_TYPE_USERATTR       = 0x300,
    LFS_TYPE_FROM           = 0x100,
    LFS_TYPE_TAIL           = 0x600,
    LFS_TYPE_GLOBALS        = 0x700,
    LFS_TYPE_CRC            = 0x500,

    LFS_TYPE_CREATE         = 0x401,
    LFS_TYPE_DELETE         = 0x4ff,
    LFS_TYPE_SUPERBLOCK     = 0x0ff,
    LFS_TYPE_DIRSTRUCT      = 0x200,
    LFS_TYPE_CTZSTRUCT      = 0x202,
    LFS_TYPE_INLINESTRUCT   = 0x201,
    LFS_TYPE_SOFTTAIL       = 0x600,
    LFS_TYPE_HARDTAIL       = 0x601,
    LFS_TYPE_MOVESTATE      = 0x7ff,
    LFS_TYPE_CCRC           = 0x500,
    LFS_TYPE_FCRC           = 0x5ff,

    LFS_FROM_NOOP           = 0x000,
    LFS_FROM_MOVE           = 0x101,
    LFS_FROM_USERATTRS      = 0x102,
};

// File open flags
enum lfs_open_flags {
    LFS_O_RDONLY = 1,         // Open a file as read only
#ifndef LFS_READONLY
    LFS_O_WRONLY = 2,         // Open a file as write only
    LFS_O_RDWR   = 3,         // Open a file as read and write
    LFS_O_CREAT  = 0x0100,    // Create a file if it does not exist
    LFS_O_EXCL   = 0x0200,    // Fail if a file already exists
    LFS_O_TRUNC  = 0x0400,    // Truncate the existing file to zero size
    LFS_O_APPEND = 0x0800,    // Move to end of file on every write
#endif

#ifndef LFS_READONLY
    LFS_F_DIRTY   = 0x00010000, // File does not match storage due to write
    LFS_F_DUSTY   = 0x00020000, // File does not match storage due to desync
    LFS_F_WRITING = 0x00040000, // File has been written since last flush
#endif
    LFS_F_READING = 0x00080000, // File has been read since last flush
#ifndef LFS_READONLY
    LFS_F_ERRED   = 0x00100000, // An error occurred during write
#endif
    LFS_F_INLINE  = 0x01000000, // Currently inlined in directory entry
};

// File seek flags
enum lfs_whence_flags {
    LFS_SEEK_SET = 0,   // Seek relative to an absolute position
    LFS_SEEK_CUR = 1,   // Seek relative to the current file position
    LFS_SEEK_END = 2,   // Seek relative to the end of the file
};


// Конфигурация littlefs.
struct lfs_config {
    // Пользовательский контекст для колбэков.
    void *context;

    // Чтение блока; отрицательный код ошибки возвращается вызывающему.
    int (*read)(const struct lfs_config *c, lfs_block_t block,
            lfs_off_t off, void *buffer, lfs_size_t size);

    // Запись в стёртый блок; LFS_ERR_CORRUPT помечает блок плохим.
    int (*prog)(const struct lfs_config *c, lfs_block_t block,
            lfs_off_t off, const void *buffer, lfs_size_t size);

    // Стирание блока; LFS_ERR_CORRUPT помечает блок плохим.
    int (*erase)(const struct lfs_config *c, lfs_block_t block);

    // Сброс на устройство.
    int (*sync)(const struct lfs_config *c);

#ifdef LFS_THREADSAFE
    int (*lock)(const struct lfs_config *c);

    int (*unlock)(const struct lfs_config *c);
#endif

    // Минимальный размер чтения; все операции кратны.
    lfs_size_t read_size;

    // Минимальный размер записи; все операции кратны.
    lfs_size_t prog_size;

    // Размер стираемого блока; кратен read_size и prog_size, на RAM не влияет.
    // Не-inline файл занимает минимум один блок.
    lfs_size_t block_size;

    // Число блоков; 0 — взять с диска.
    lfs_size_t block_count;

    // Циклов стирания до переноса метаданных (обычно 100-1000); -1 — выкл.
    int32_t block_cycles;

    // Размер кэша (read, prog и по одному на файл); кратен read_size/prog_size
    // и делит block_size.
    lfs_size_t cache_size;

    // Размер bitmap lookahead; байт отслеживает 8 блоков.
    lfs_size_t lookahead_size;

    // Порог компактирования в lfs_fs_gc; 0 — ~88% block_size, -1 — выкл.
    lfs_size_t compact_thresh;

    // Статический буфер чтения; должен быть cache_size.
    void *read_buffer;

    // Статический буфер записи; должен быть cache_size.
    void *prog_buffer;

    // Статический lookahead-буфер; должен быть lookahead_size.
    void *lookahead_buffer;

    // Лимит имён; 0 — LFS_NAME_MAX или значение с диска.
    lfs_size_t name_max;

    // Лимит размера файла (<= LFS_FILE_MAX); 0 — по умолчанию/с диска.
    lfs_size_t file_max;

    // Лимит атрибутов (<= LFS_ATTR_MAX); 0 — по умолчанию/с диска.
    lfs_size_t attr_max;

    // Лимит метаданных (<= block_size); 0 — block_size.
    lfs_size_t metadata_max;

    // Лимит inline-файлов; <= cache_size, attr_max и block_size/8.
    // 0 — максимально возможный, -1 — выключить.
    lfs_size_t inline_max;

#ifdef LFS_MULTIVERSION
    // Версия диска major<<16 | minor; 0 — текущая (часть возможностей теряется).
    uint32_t disk_version;
#endif
};

// Информация о файле/каталоге.
struct lfs_info {
    // LFS_TYPE_REG или LFS_TYPE_DIR.
    uint8_t type;

    // Размер (только для REG), 32 бита.
    lfs_size_t size;

    // Строка с нулём в конце; до LFS_NAME_MAX+1 байт.
    char name[LFS_NAME_MAX+1];
};

// Информация о ФС.
struct lfs_fsinfo {
    uint32_t disk_version;
    lfs_size_t block_size;
    lfs_size_t block_count;
    lfs_size_t name_max;
    lfs_size_t file_max;
    lfs_size_t attr_max;
};

// Атрибут, записываемый атомарно с файлом.
struct lfs_attr {
    // 8-битный идентификатор типа.
    uint8_t type;
    void *buffer;
    // Размер в байтах, <= LFS_ATTR_MAX.
    lfs_size_t size;
};

// Дополнительная конфигурация lfs_file_opencfg.
struct lfs_file_config {
    // Статический буфер файла; должен быть cache_size.
    void *buffer;

    // Атрибуты читаются при открытии и пишутся при sync/close.
    // При чтении короткий дополняется нулями, длинный обрезается.
    struct lfs_attr *attrs;

    lfs_size_t attr_count;
};


typedef struct lfs_cache {
    lfs_block_t block;
    lfs_off_t off;
    lfs_size_t size;
    uint8_t *buffer;
} lfs_cache_t;

typedef struct lfs_mdir {
    lfs_block_t pair[2];
    uint32_t rev;
    lfs_off_t off;
    uint32_t etag;
    uint16_t count;
    bool erased;
    bool split;
    lfs_block_t tail[2];
} lfs_mdir_t;

typedef struct lfs_dir {
    struct lfs_dir *next;
    uint16_t id;
    uint8_t type;
    lfs_mdir_t m;

    lfs_off_t pos;
    lfs_block_t head[2];
} lfs_dir_t;

typedef struct lfs_file {
    struct lfs_file *next;
    uint16_t id;
    uint8_t type;
    lfs_mdir_t m;

    struct lfs_ctz {
        lfs_block_t head;
        lfs_size_t size;
    } ctz;

    uint32_t flags;
    lfs_off_t pos;
    lfs_block_t block;
    lfs_off_t off;
    lfs_cache_t cache;

    const struct lfs_file_config *cfg;
} lfs_file_t;

typedef struct lfs_superblock {
    uint32_t version;
    lfs_size_t block_size;
    lfs_size_t block_count;
    lfs_size_t name_max;
    lfs_size_t file_max;
    lfs_size_t attr_max;
} lfs_superblock_t;

typedef struct lfs_gstate {
    uint32_t tag;
    lfs_block_t pair[2];
} lfs_gstate_t;

typedef struct lfs {
    lfs_cache_t rcache;
    lfs_cache_t pcache;

    lfs_block_t root[2];
    struct lfs_mlist {
        struct lfs_mlist *next;
        uint16_t id;
        uint8_t type;
        lfs_mdir_t m;
    } *mlist;
    uint32_t seed;

    lfs_gstate_t gstate;
    lfs_gstate_t gdisk;
    lfs_gstate_t gdelta;

    struct lfs_lookahead {
        lfs_block_t start;
        lfs_block_t size;
        lfs_block_t next;
        lfs_block_t ckpoint;
        uint8_t *buffer;
    } lookahead;

    const struct lfs_config *cfg;
    lfs_size_t block_count;
    lfs_size_t name_max;
    lfs_size_t file_max;
    lfs_size_t attr_max;
    lfs_size_t inline_max;

#ifdef LFS_MIGRATE
    struct lfs1 *lfs1;
#endif
} lfs_t;


/// Filesystem functions ///

#ifndef LFS_READONLY
// Форматировать устройство; lfs затирается, ФС не монтируется; config обнулён.
int lfs_format(lfs_t *lfs, const struct lfs_config *config);
#endif

// Смонтировать; lfs и config живы пока смонтировано, config обнулён.
int lfs_mount(lfs_t *lfs, const struct lfs_config *config);

// Размонтировать и освободить ресурсы.
int lfs_unmount(lfs_t *lfs);

/// General operations ///

#ifndef LFS_READONLY
// Удалить файл или пустой каталог.
int lfs_remove(lfs_t *lfs, const char *path);
#endif

#ifndef LFS_READONLY
// Переименовать; тип назначения совпадает с источником, каталог пуст.
int lfs_rename(lfs_t *lfs, const char *oldpath, const char *newpath);
#endif

// Заполнить lfs_info.
int lfs_stat(lfs_t *lfs, const char *path, struct lfs_info *info);

// Вернуть размер атрибута на диске; нет — LFS_ERR_NOATTR и нули в буфере.
// Короткий дополняется нулями, длинный обрезается.
lfs_ssize_t lfs_getattr(lfs_t *lfs, const char *path,
        uint8_t type, void *buffer, lfs_size_t size);

#ifndef LFS_READONLY
// Установить атрибут; отсутствующий создаётся неявно.
int lfs_setattr(lfs_t *lfs, const char *path,
        uint8_t type, const void *buffer, lfs_size_t size);
#endif

#ifndef LFS_READONLY
// Удалить атрибут; если его нет — ничего не делать.
int lfs_removeattr(lfs_t *lfs, const char *path, uint8_t type);
#endif


/// File operations ///

#ifndef LFS_NO_MALLOC
// Открыть файл; flags — сумма lfs_open_flags.
int lfs_file_open(lfs_t *lfs, lfs_file_t *file,
        const char *path, int flags);

// При LFS_NO_MALLOC открытие даёт LFS_ERR_NOMEM; нужен opencfg с buffer.
#endif

// Открыть с lfs_file_config; config жив пока файл открыт и обнулён.
int lfs_file_opencfg(lfs_t *lfs, lfs_file_t *file,
        const char *path, int flags,
        const struct lfs_file_config *config);

// Закрыть; несохранённые записи сбрасываются.
int lfs_file_close(lfs_t *lfs, lfs_file_t *file);

// Сбросить записи на носитель.
int lfs_file_sync(lfs_t *lfs, lfs_file_t *file);

// Прочитать до size байт; вернуть прочитанное.
lfs_ssize_t lfs_file_read(lfs_t *lfs, lfs_file_t *file,
        void *buffer, lfs_size_t size);

#ifndef LFS_READONLY
// Записать; на диск попадает при sync/close.
lfs_ssize_t lfs_file_write(lfs_t *lfs, lfs_file_t *file,
        const void *buffer, lfs_size_t size);
#endif

// Сместить позицию на off относительно whence.
lfs_soff_t lfs_file_seek(lfs_t *lfs, lfs_file_t *file,
        lfs_soff_t off, int whence);

#ifndef LFS_READONLY
// Обрезать файл до size.
int lfs_file_truncate(lfs_t *lfs, lfs_file_t *file, lfs_off_t size);
#endif

// Текущая позиция (= seek(0, CUR)).
lfs_soff_t lfs_file_tell(lfs_t *lfs, lfs_file_t *file);

// В начало (= seek(0, SET)).
int lfs_file_rewind(lfs_t *lfs, lfs_file_t *file);

// Размер файла (= seek(0, END)).
lfs_soff_t lfs_file_size(lfs_t *lfs, lfs_file_t *file);


/// Directory operations ///

#ifndef LFS_READONLY
// Создать каталог.
int lfs_mkdir(lfs_t *lfs, const char *path);
#endif

// Открыть каталог для чтения.
int lfs_dir_open(lfs_t *lfs, lfs_dir_t *dir, const char *path);

// Закрыть каталог.
int lfs_dir_close(lfs_t *lfs, lfs_dir_t *dir);

// 1 — запись, 0 — конец каталога.
int lfs_dir_read(lfs_t *lfs, lfs_dir_t *dir, struct lfs_info *info);

// Позиция из lfs_dir_tell.
int lfs_dir_seek(lfs_t *lfs, lfs_dir_t *dir, lfs_off_t off);

// Непрозрачная позиция для lfs_dir_seek.
lfs_soff_t lfs_dir_tell(lfs_t *lfs, lfs_dir_t *dir);

// В начало каталога.
int lfs_dir_rewind(lfs_t *lfs, lfs_dir_t *dir);


/// Filesystem-level filesystem operations

// Заполнить fsinfo с диска.
int lfs_fs_stat(lfs_t *lfs, struct lfs_fsinfo *fsinfo);

// Оценка занятых блоков; COW может завышать результат.
lfs_ssize_t lfs_fs_size(lfs_t *lfs);

// Вызвать cb для каждого занятого блока.
int lfs_fs_traverse(lfs_t *lfs, int (*cb)(void*, lfs_block_t), void *data);

#ifndef LFS_READONLY
// Сделать ФС согласованной заранее (иначе при первой записи).
int lfs_fs_mkconsistent(lfs_t *lfs);
#endif

#ifndef LFS_READONLY
// mkconsistent, компактирование > compact_thresh, заполнение аллокатора.
int lfs_fs_gc(lfs_t *lfs);
#endif

#ifndef LFS_READONLY
// Изменить block_count; с LFS_SHRINKNONRELOCATING — уменьшить, если блоки свободны.
int lfs_fs_grow(lfs_t *lfs, lfs_size_t block_count);
#endif

#ifndef LFS_READONLY
#ifdef LFS_MIGRATE
// Миграция с прошлой версии: как format, но с переносом данных.
int lfs_migrate(lfs_t *lfs, const struct lfs_config *cfg);
#endif
#endif


#ifdef __cplusplus
} /* extern "C" */
#endif

#endif
