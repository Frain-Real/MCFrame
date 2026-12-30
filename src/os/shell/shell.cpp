// shell.cpp
#if defined(__GNUC__)
#pragma GCC optimize("Os")
#endif
#include "shell.hpp"

namespace {
bool starts_with(const char* s, const char* prefix, embed::Size n) noexcept {
    for (embed::Size i = 0u; i < n; ++i) {
        if (s[i] != prefix[i]) return false;
    }
    return true;
}

embed::Size text_len(const char* s, embed::Size cap) noexcept {
    embed::Size n = 0u;
    while (n < cap && s[n] != '\0') ++n;
    return n;
}
} // namespace

namespace embed::shell {

void Console::init(Writer writer, void* ctx) noexcept {
    write_ = writer;
    write_ctx_ = ctx;
    restricted_ = false;
    echo_ = true;
    reset_line();
    clear_history();
    swallow_lf_ = false;
    table_count_ = 0u;
    for (Size i = 0u; i < kMaxTables; ++i) {
        tables_[i] = nullptr;
        table_counts_[i] = 0u;
    }

    Size n = 0u;
    const Command* builtin = builtins(n);
    (void)add(builtin, n);
}

bool Console::add(const Command* commands, Size count) noexcept {
    if (commands == nullptr || count == 0u) return false;
    if (table_count_ >= kMaxTables) return false;
    tables_[table_count_] = commands;
    table_counts_[table_count_] = count;
    ++table_count_;
    return true;
}

const Command* Console::find(const char* name, Size name_len) const noexcept {
    for (Size t = 0u; t < table_count_; ++t) {
        const Command* table = tables_[t];
        for (Size i = 0u; i < table_counts_[t]; ++i) {
            const char* cmd = table[i].name;
            if (cmd == nullptr) continue;
            Size n = 0u;
            while (cmd[n] != '\0') ++n;
            if (n == name_len && starts_with(cmd, name, n)) return &table[i];
        }
    }
    return nullptr;
}

void Console::feed(char c) noexcept {
    if (escape_ != 0u) {
        handle_escape(c);
        return;
    }

    // Терминалы в режиме CRLF шлют "\r\n": второй байт не должен выглядеть
    // как ввод пустой строки (иначе на каждую команду печатается лишний
    // prompt). Одиночные '\r' и '\n' равноправны.
    if (swallow_lf_) {
        swallow_lf_ = false;
        if (c == '\n') return;
    }

    if (c == 0x03) { // Ctrl+C — отменить текущую строку.
        swallow_lf_ = false;
        reset_line();
        write("^C\r\n");
        prompt();
        return;
    }

    if (c == '\r' || c == '\n') {
        if (c == '\r') swallow_lf_ = true;
        if (overflow_) {
            // Сообщение и перевод строки уже выданы при переполнении.
            reset_line();
            prompt();
            return;
        }
        if (echo_) write("\r\n");
        line_[len_] = '\0';
        history_add();
        execute(line_);
        reset_line();
        prompt();
        return;
    }

    if (overflow_) return;

    if (c == '\b' || c == 127) {
        erase_before_cursor();
        return;
    }

    if (c == '\t') {
        complete();
        return;
    }

    if (c == 0x1b) {
        escape_ = 1u;
        csi_param_ = 0u;
        return;
    }

    if (c < 32 || c >= 127) return;

    // Хвост длинной строки не теряется молча: строка помечается
    // переполненной и отбрасывается целиком. Иначе усечённая команда могла
    // бы выполниться с другим смыслом.
    if ((len_ + 1u) >= kLineMax) {
        overflow_ = true;
        in_history_ = false;
        write("\r\nline too long (max 63 chars), command discarded\r\n");
        return;
    }
    insert_char(c);
}

void Console::reset_line() noexcept {
    len_ = 0u;
    cursor_ = 0u;
    overflow_ = false;
    in_history_ = false;
    escape_ = 0u;
    csi_param_ = 0u;
    draft_len_ = 0u;
    line_[0] = '\0';
}

void Console::redraw() noexcept {
    if (!echo_) return;
    write("\r");
    prompt();
    if (len_ > 0u) write(line_);
    write("\x1b[K");
    const Size back = len_ - cursor_;
    if (back > 0u) {
        write("\x1b[");
        write_u32(back);
        write("D");
    }
}

void Console::insert_char(char c) noexcept {
    if (cursor_ < len_) {
        for (Size i = len_; i > cursor_; --i) line_[i] = line_[i - 1u];
    }
    line_[cursor_] = c;
    ++cursor_;
    ++len_;
    line_[len_] = '\0';
    if (!echo_) return;
    if (cursor_ == len_) {
        const char echo[2] = {c, '\0'};
        write(echo);
    } else {
        redraw();
    }
}

void Console::erase_before_cursor() noexcept {
    if (cursor_ == 0u) return;
    for (Size i = cursor_ - 1u; i + 1u < len_; ++i) {
        line_[i] = line_[i + 1u];
    }
    --cursor_;
    --len_;
    line_[len_] = '\0';
    redraw();
}

void Console::delete_at_cursor() noexcept {
    if (cursor_ >= len_) return;
    for (Size i = cursor_; i + 1u < len_; ++i) {
        line_[i] = line_[i + 1u];
    }
    --len_;
    line_[len_] = '\0';
    redraw();
}

void Console::history_load(Size index) noexcept {
    if (index >= history_count_) return;
    const char* src = history_[index];
    Size n = 0u;
    while (n + 1u < kLineMax && src[n] != '\0') {
        line_[n] = src[n];
        ++n;
    }
    len_ = n;
    cursor_ = n;
    line_[n] = '\0';
}

void Console::history_add() noexcept {
    if (len_ == 0u) return;

    // Подряд идущие повторы не засоряют историю.
    if (history_count_ > 0u) {
        const char* last = history_[history_count_ - 1u];
        Size n = 0u;
        while (n < len_ && last[n] == line_[n]) ++n;
        if (n == len_ && last[n] == '\0') return;
    }

    Size slot = history_count_;
    if (history_count_ < kHistoryMax) {
        ++history_count_;
    } else {
        for (Size i = 1u; i < kHistoryMax; ++i) {
            for (Size j = 0u; j < kLineMax; ++j) {
                history_[i - 1u][j] = history_[i][j];
            }
        }
        slot = kHistoryMax - 1u;
    }
    for (Size i = 0u; i < len_; ++i) history_[slot][i] = line_[i];
    history_[slot][len_] = '\0';
}

void Console::history_prev() noexcept {
    if (history_count_ == 0u) return;
    if (!in_history_) {
        draft_len_ = len_;
        for (Size i = 0u; i < len_; ++i) draft_[i] = line_[i];
        draft_[len_] = '\0';
        in_history_ = true;
        history_index_ = history_count_ - 1u;
    } else if (history_index_ > 0u) {
        --history_index_;
    } else {
        return;
    }
    history_load(history_index_);
    redraw();
}

void Console::history_next() noexcept {
    if (!in_history_) return;
    if (history_index_ + 1u < history_count_) {
        ++history_index_;
        history_load(history_index_);
    } else {
        in_history_ = false;
        for (Size i = 0u; i < draft_len_; ++i) line_[i] = draft_[i];
        len_ = draft_len_;
        cursor_ = len_;
        line_[len_] = '\0';
    }
    redraw();
}

void Console::complete() noexcept {
    if (overflow_ || cursor_ != len_) return;
    for (Size i = 0u; i < len_; ++i) {
        if (line_[i] == ' ') return;
    }

    Size matches = 0u;
    const char* only = nullptr;
    Size only_len = 0u;
    for (Size t = 0u; t < table_count_; ++t) {
        const Command* table = tables_[t];
        for (Size i = 0u; i < table_counts_[t]; ++i) {
            const char* name = table[i].name;
            if (name == nullptr) continue;
            const Size nl = text_len(name, kLineMax);
            if (nl < len_ || !starts_with(name, line_, len_)) continue;
            ++matches;
            only = name;
            only_len = nl;
        }
    }
    if (matches == 0u) return;

    if (matches == 1u) {
        if (only_len + 1u >= kLineMax) return;
        for (Size i = 0u; i < only_len; ++i) line_[i] = only[i];
        line_[only_len] = ' ';
        len_ = only_len + 1u;
        cursor_ = len_;
        line_[len_] = '\0';
        if (echo_) redraw();
        return;
    }

    if (!echo_) return;
    write("\r\n");
    for (Size t = 0u; t < table_count_; ++t) {
        const Command* table = tables_[t];
        for (Size i = 0u; i < table_counts_[t]; ++i) {
            const char* name = table[i].name;
            if (name == nullptr) continue;
            const Size nl = text_len(name, kLineMax);
            if (nl < len_ || !starts_with(name, line_, len_)) continue;
            write(name);
            write("  ");
        }
    }
    write("\r\n");
    redraw();
}

void Console::handle_escape(char c) noexcept {
    if (escape_ == 1u) {
        if (c == '[' || c == 'O') {
            escape_ = 2u;
            csi_param_ = 0u;
            return;
        }
        escape_ = 0u;
        return;
    }

    if (c == 0x1b) {
        escape_ = 1u;
        csi_param_ = 0u;
        return;
    }
    if (c >= '0' && c <= '9') {
        if (csi_param_ < 1000u) {
            csi_param_ = csi_param_ * 10u + static_cast<uint32_t>(c - '0');
        }
        return;
    }
    if (c == ';') return;

    const char final = c;
    const uint32_t param = csi_param_;
    escape_ = 0u;
    csi_param_ = 0u;
    if (overflow_) return;

    if (final == 'A') {
        history_prev();
    } else if (final == 'B') {
        history_next();
    } else if (final == 'C') {
        if (cursor_ < len_) {
            ++cursor_;
            if (echo_) write("\x1b[C");
        }
    } else if (final == 'D') {
        if (cursor_ > 0u) {
            --cursor_;
            if (echo_) write("\x1b[D");
        }
    } else if (final == 'H' || (final == '~' && param == 1u)) {
        cursor_ = 0u;
        redraw();
    } else if (final == 'F' || (final == '~' && param == 4u)) {
        cursor_ = len_;
        redraw();
    } else if (final == '~' && param == 3u) {
        delete_at_cursor();
    }
}

void Console::execute(const char* text) noexcept {
    if (text == nullptr) return;

    const char* p = text;
    while (*p == ' ') ++p;
    if (*p == '\0') return;

    const char* name = p;
    while (*p != '\0' && *p != ' ') ++p;
    const Size name_len = static_cast<Size>(p - name);

    while (*p == ' ') ++p;
    const char* args = p;

    const Command* cmd = find(name, name_len);
    if (cmd == nullptr) {
        write("unknown command: ");
        char tmp[Console::kLineMax];
        Size n = 0u;
        while (name[n] != '\0' && n + 1u < sizeof(tmp)) {
            tmp[n] = name[n];
            ++n;
        }
        tmp[n] = '\0';
        write(tmp);
        write("\n");
        return;
    }
    if (restricted_ && (cmd->flags & kCommandDangerous) != 0u) {
        write("denied: dangerous command disabled: ");
        char tmp[Console::kLineMax];
        Size n = 0u;
        while (name[n] != '\0' && n + 1u < sizeof(tmp)) {
            tmp[n] = name[n];
            ++n;
        }
        tmp[n] = '\0';
        write(tmp);
        write("\n");
        return;
    }
    if ((cmd->flags & kCommandDangerous) != 0u &&
        !has_confirmation_flag(args)) {
        write("dangerous command requires --yes: ");
        char tmp[Console::kLineMax];
        Size n = 0u;
        while (name[n] != '\0' && n + 1u < sizeof(tmp)) {
            tmp[n] = name[n];
            ++n;
        }
        tmp[n] = '\0';
        write(tmp);
        write(" --yes\n");
        return;
    }
    if (cmd->run != nullptr) cmd->run(*this, args);
}

void Console::write(const char* text) noexcept {
    if (write_ != nullptr && text != nullptr) write_(write_ctx_, text);
}

void Console::write_u32(uint32_t value) noexcept {
    char buf[11];
    uint32_t n = 0u;
    do {
        buf[n++] = static_cast<char>('0' + (value % 10u));
        value /= 10u;
    } while (value != 0u && n < sizeof(buf));
    char out[11];
    for (uint32_t i = 0u; i < n; ++i) out[i] = buf[n - 1u - i];
    out[n] = '\0';
    write(out);
}

void Console::write_u64(uint64_t value) noexcept {
    if (value <= 0xFFFFFFFFu) {
        write_u32(static_cast<uint32_t>(value));
        return;
    }
    // Старшая часть отдельно: на F103 64-битное деление на 10 использует
    // библиотечную rutinu, но shell — не горячий путь.
    char buf[21];
    uint32_t n = 0u;
    do {
        buf[n++] = static_cast<char>('0' + static_cast<char>(value % 10u));
        value /= 10u;
    } while (value != 0u && n < sizeof(buf));
    char out[21];
    for (uint32_t i = 0u; i < n; ++i) out[i] = buf[n - 1u - i];
    out[n] = '\0';
    write(out);
}

void Console::write_hex(uint32_t value) noexcept {
    static const char kHex[] = "0123456789ABCDEF";
    char out[11];
    out[0] = '0';
    out[1] = 'x';
    for (uint32_t i = 0u; i < 8u; ++i) {
        out[2u + i] = kHex[(value >> (28u - 4u * i)) & 0xFu];
    }
    out[10] = '\0';
    write(out);
}

void Console::prompt() noexcept {
    write("> ");
}

void Console::help() noexcept {
    for (Size t = 0u; t < table_count_; ++t) {
        const Command* table = tables_[t];
        for (Size i = 0u; i < table_counts_[t]; ++i) {
            if (table[i].name == nullptr) continue;
            write("  ");
            write(table[i].name);
            if (table[i].help != nullptr) {
                write(" - ");
                write(table[i].help);
            }
            if ((table[i].flags & kCommandDangerous) != 0u) {
                write(" [requires --yes]");
            }
            write("\n");
        }
    }
}

Size Console::command_count() const noexcept {
    Size n = 0u;
    for (Size t = 0u; t < table_count_; ++t) n += table_counts_[t];
    return n;
}

void Console::bind_writer(Writer writer, void* ctx) noexcept {
    write_ = writer;
    write_ctx_ = ctx;
}

bool Console::copy_commands(const Console& other) noexcept {
    if (&other == this) return true;
    table_count_ = 0u;
    for (Size i = 0u; i < kMaxTables; ++i) {
        tables_[i] = nullptr;
        table_counts_[i] = 0u;
    }
    for (Size t = 0u; t < other.table_count_; ++t) {
        if (!add(other.tables_[t], other.table_counts_[t])) return false;
    }
    return true;
}

void Console::reset_input() noexcept {
    reset_line();
    swallow_lf_ = false;
}

void Console::clear_history() noexcept {
    history_count_ = 0u;
    history_index_ = 0u;
    in_history_ = false;
    draft_len_ = 0u;
}

} // namespace embed::shell
