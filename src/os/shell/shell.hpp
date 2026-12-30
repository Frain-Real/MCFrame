// shell.hpp
// ---------------------------------------------------------------------------
// Минималистичная командная консоль: строка → команда → вывод.
//
// НЕ ЗНАЕТ про UART. Приложение кормит её символами из своего цикла
// (uart.read(...)) и получает вывод через writer. Так shell не тянет
// драйверы в ядро и одинаково работает поверх UART, USB CDC или mock.
//
// Встроенные команды: help, ps, free, stats, log, reboot.
// `wd` и `ota` — отдельные опциональные заголовки, чтобы не тянуть
// watchdog/OTA в образ, которому они не нужны.
// ---------------------------------------------------------------------------
#pragma once

#include "../common.hpp"

namespace embed::shell {

using Writer = void (*)(void* ctx, const char* text) noexcept;

/// Флаги команды.
constexpr uint8_t kCommandDangerous = 0x01u;

/// Человекочитаемое имя статуса и подсказка, что делать дальше. Shell не
/// возвращает код команды (обработчик — void), поэтому единый текст здесь —
/// то, что видит пользователь в диагностических командах и сообщениях об
/// ошибках; числовой код Status при необходимости печатается рядом.
inline const char* status_text(Status st) noexcept {
    switch (st) {
        case Status::Ok:              return "ok";
        case Status::InvalidArg:      return "invalid argument";
        case Status::NoMemory:        return "out of memory";
        case Status::Busy:            return "busy, try again";
        case Status::Timeout:         return "timeout (no response from device)";
        case Status::NotFound:        return "not found";
        case Status::AlreadyExists:   return "already exists";
        case Status::PermissionDenied:return "permission denied";
        case Status::NotSupported:    return "not supported by platform or configuration";
        case Status::HardwareError:   return "hardware error";
        case Status::Unavailable:     return "service unavailable (not started?)";
        case Status::Fault:           return "fault recorded (check log)";
        case Status::Aborted:         return "operation aborted";
        case Status::TimeNotSynced:   return "time not synchronized (set clock or sync NTP)";
        case Status::Overflow:        return "buffer overflow";
        case Status::Corruption:      return "data corrupted (check image or CRC)";
    }
    return "unknown error";
}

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

    /// Добавить таблицу команд. Указатель должен жить дольше консоли
    /// (обычно — статический массив).
    bool add(const Command* commands, Size count) noexcept;

    /// Подать один принятый символ.
    ///
    /// Строку завершает '\r' или '\n' (пара CRLF воспринимается как один
    /// перевод строки). Поддерживаются эхо ввода, '\b'/DEL, стрелки влево/
    /// вправо, стрелки вверх/вниз (история), Tab (имена команд), Home/End,
    /// Delete и Ctrl+C. Если строка длиннее kLineMax - 1, консоль сообщает
    /// о переполнении и отбрасывает её целиком, а не исполняет усечённую.
    void feed(char c) noexcept;

    /// Исполнить готовую строку (без завершающего перевода).
    void execute(const char* text) noexcept;

    void write(const char* text) noexcept;
    void write_u32(uint32_t value) noexcept;
    void write_u64(uint64_t value) noexcept;
    void write_hex(uint32_t value) noexcept;
    void prompt() noexcept;

    /// Напечатать список всех зарегистрированных команд.
    void help() noexcept;

    Size command_count() const noexcept;

    /// Подменить только приёмник вывода (например, при подключении TCP).
    void bind_writer(Writer writer, void* ctx) noexcept;
    Writer writer() const noexcept { return write_; }
    void* writer_ctx() const noexcept { return write_ctx_; }

    /// Эхо ввода и перерисовка строки. По умолчанию включено; выключайте,
    /// только если терминал сам делает локальное эхо и редактирование.
    void set_echo(bool enabled) noexcept { echo_ = enabled; }
    bool echo() const noexcept { return echo_; }

    /// Ограниченная консоль не исполняет команды с kCommandDangerous.
    /// Нужна для консолей, доступных удалённо или без подтверждения.
    void set_restricted(bool restricted) noexcept { restricted_ = restricted; }
    bool restricted() const noexcept { return restricted_; }

    /// Скопировать таблицы команд (без строки ввода и приёмника вывода).
    /// Нужно сетевой сессии, чтобы у каждого подключения был свой ввод.
    bool copy_commands(const Console& other) noexcept;

    /// Сбросить набранную, но не исполненную строку.
    void reset_input() noexcept;

    /// Очистить историю команд (например, при новом TCP-подключении).
    void clear_history() noexcept;
};

/// Статическая таблица встроенных команд (определена в shell_builtins.cpp).
const Command* builtins(Size& count) noexcept;

} // namespace embed::shell
