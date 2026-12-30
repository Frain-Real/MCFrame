// Минималистичная консоль без привязки к транспорту: приложение подаёт
// символы и получает вывод через writer. `wd`/`ota` подключаются отдельно.
#pragma once

#include "../common.hpp"

namespace embed::shell {

using Writer = void (*)(void* ctx, const char* text) noexcept;

/// Флаги команды.
constexpr uint8_t kCommandDangerous = 0x01u;

/// Явное подтверждение опасного действия отдельным словом `--yes`.
inline bool has_confirmation_flag(const char* args) noexcept {
    if (args == nullptr) return false;
    const char* p = args;
    for (;;) {
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '\0') return false;
        const char* start = p;
        while (*p != '\0' && *p != ' ' && *p != '\t') ++p;
        if (static_cast<Size>(p - start) == 5u && start[0] == '-' &&
            start[1] == '-' && start[2] == 'y' && start[3] == 'e' &&
            start[4] == 's') {
            return true;
        }
    }
}

struct Command {
    const char* name;
    const char* help;
    void (*run)(class Console& console, const char* args);
    uint8_t     flags = 0u;
};

class Console {
public:
    static constexpr Size kLineMax = 64;
    static constexpr Size kMaxTables = 4;

private:
    static constexpr Size kHistoryMax = 4;

    char         line_[kLineMax] = {};
    Size         len_ = 0u;
    Size         cursor_ = 0u;
    bool         overflow_ = false;
    bool         swallow_lf_ = false;
    bool         restricted_ = false;
    bool         echo_ = true;
    bool         in_history_ = false;
    uint8_t      escape_ = 0u;
    uint32_t     csi_param_ = 0u;
    Writer       write_ = nullptr;
    void*        write_ctx_ = nullptr;

    char         draft_[kLineMax] = {};
    Size         draft_len_ = 0u;
    char         history_[kHistoryMax][kLineMax] = {};
    Size         history_count_ = 0u;
    Size         history_index_ = 0u;

    const Command* tables_[kMaxTables] = {};
    Size           table_counts_[kMaxTables] = {};
    Size           table_count_ = 0u;

    const Command* find(const char* name, Size name_len) const noexcept;
    void reset_line() noexcept;
    void redraw() noexcept;
    void insert_char(char c) noexcept;
    void erase_before_cursor() noexcept;
    void delete_at_cursor() noexcept;
    void history_load(Size index) noexcept;
    void history_add() noexcept;
    void history_prev() noexcept;
    void history_next() noexcept;
    void complete() noexcept;
    void handle_escape(char c) noexcept;

public:
    Console() noexcept = default;
    Console(const Console&)            = delete;
    Console& operator=(const Console&) = delete;

    /// Настроить вывод и добавить встроенные команды.
    void init(Writer writer, void* ctx) noexcept;

/// Таблица команд должна жить дольше консоли.
    bool add(const Command* commands, Size count) noexcept;

    /// Один символ; CR/LF завершают строку (CRLF — один перевод). Есть
    /// история, Tab, Home/End, Delete и Ctrl+C. Строку длиннее kLineMax-1
    /// консоль отбрасывает целиком, а не исполняет усечённой.
    void feed(char c) noexcept;

    /// Исполнить готовую строку (без завершающего перевода).
    void execute(const char* text) noexcept;

    void write(const char* text) noexcept;
    void write_u32(uint32_t value) noexcept;
    void write_u64(uint64_t value) noexcept;
    void write_hex(uint32_t value) noexcept;
    void prompt() noexcept;

    void help() noexcept;

    Size command_count() const noexcept;

    /// Подменить только приёмник вывода (например, при подключении TCP).
    void bind_writer(Writer writer, void* ctx) noexcept;
    Writer writer() const noexcept { return write_; }
    void* writer_ctx() const noexcept { return write_ctx_; }

    /// Эхо и перерисовка; выключайте, если терминал делает локальное эхо.
    void set_echo(bool enabled) noexcept { echo_ = enabled; }
    bool echo() const noexcept { return echo_; }

    /// Ограниченная консоль не исполняет команды с kCommandDangerous.
    void set_restricted(bool restricted) noexcept { restricted_ = restricted; }
    bool restricted() const noexcept { return restricted_; }

    /// Скопировать таблицы команд (нужно сетевой сессии со своим вводом).
    bool copy_commands(const Console& other) noexcept;

    /// Сбросить набранную, но не исполненную строку.
    void reset_input() noexcept;

    /// Очистить историю (например, при новом TCP-подключении).
    void clear_history() noexcept;
};

/// Статическая таблица встроенных команд (определена в shell_builtins.cpp).
const Command* builtins(Size& count) noexcept;

} // namespace embed::shell
