#if defined(__GNUC__)
#pragma GCC optimize("Os")
#endif
#include "shell.hpp"

namespace {
bool is_separator(char c) noexcept {
    return c == ' ' || c == '\t';
}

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

bool is_cont(unsigned char c) noexcept {
    return (c & 0xC0u) == 0x80u;
}

// Начало UTF-8 символа, заканчивающегося перед pos.
embed::Size prev_cp(const char* s, embed::Size pos) noexcept {
    if (pos == 0u) return 0u;
    embed::Size p = pos - 1u;
    while (p > 0u && is_cont(static_cast<unsigned char>(s[p]))) --p;
    return p;
}

// Конец UTF-8 символа, начинающегося в pos.
embed::Size next_cp(const char* s, embed::Size pos, embed::Size len) noexcept {
    if (pos >= len) return len;
    embed::Size p = pos + 1u;
    while (p < len && is_cont(static_cast<unsigned char>(s[p]))) ++p;
    return p;
}

// Условная ширина для перемещения курсора: один столбец на символ.
embed::Size cp_columns(const char* s, embed::Size len) noexcept {
    embed::Size cols = 0u;
    embed::Size p = 0u;
    while (p < len) {
        p = next_cp(s, p, len);
        ++cols;
    }
    return cols;
}
} // namespace

namespace embed::shell {

void Console::init(Writer writer, void* ctx) noexcept {
    write_ = writer;
    write_ctx_ = ctx;
    restricted_ = false;
    echo_ = true;
    last_cr_ = false;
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
    if (commands == nullptr || count == 0u) {
        write("shell: invalid command table\n");
        return false;
    }
    if (table_count_ >= kMaxTables) {
        write("shell: command table limit reached (");
        write_u32(static_cast<uint32_t>(kMaxTables));
        write("), table not registered\n");
        return false;
    }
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
    // Ctrl+C прерывает строку даже посреди CSI-последовательности.
    if (c == 0x03) {
        swallow_lf_ = false;
        reset_line();
        write("^C\r\n");
        prompt();
        return;
    }

    if (escape_ != 0u) {
        handle_escape(c);
        return;
    }

    // CRLF: второй байт не должен выглядеть вводом пустой строки.
    if (swallow_lf_) {
        swallow_lf_ = false;
        if (c == '\n') return;
    }

    if (c == '\r' || c == '\n') {
        if (c == '\r') swallow_lf_ = true;
        if (overflow_) {
            // Сообщение о переполнении уже выдано.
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

    if (overflow_) {
        // Backspace возвращает к редактированию последней принятой строки.
        if (c == '\b' || c == 127) {
            overflow_ = false;
            erase_before_cursor();
        }
        return;
    }

    if (c == '\b' || c == 127) {
        erase_before_cursor();
        return;
    }

    if (c == '\t') {
        complete();
        return;
    }

    if (c == 0x01) { // Ctrl+A
        cursor_ = 0u;
        if (echo_) redraw();
        return;
    }
    if (c == 0x05) { // Ctrl+E
        cursor_ = len_;
        if (echo_) redraw();
        return;
    }
    if (c == 0x15) { // Ctrl+U
        erase_to_start();
        return;
    }
    if (c == 0x17) { // Ctrl+W
        erase_word();
        return;
    }

    if (c == 0x1b) {
        escape_ = 1u;
        csi_param_ = 0u;
        return;
    }

    if (static_cast<unsigned char>(c) < 32u || c == 127) return;

    // Длинная строка не принимается дальше; Enter её отбросит, Backspace
    // снимет переполнение и позволит продолжить редактирование.
    if ((len_ + 1u) >= kLineMax) {
        overflow_ = true;
        in_history_ = false;
        write("\r\nline too long (max ");
        write_u32(static_cast<uint32_t>(kLineMax - 1u));
        write(" chars), command discarded on Enter (Backspace to edit)\r\n");
        if (echo_) redraw();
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
    const Size back = cp_columns(line_ + cursor_, len_ - cursor_);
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
    const Size prev = prev_cp(line_, cursor_);
    const Size removed = cursor_ - prev;
    for (Size i = prev; i + removed < len_; ++i) {
        line_[i] = line_[i + removed];
    }
    cursor_ = prev;
    len_ -= removed;
    line_[len_] = '\0';
    redraw();
}

void Console::delete_at_cursor() noexcept {
    if (cursor_ >= len_) return;
    const Size next = next_cp(line_, cursor_, len_);
    const Size removed = next - cursor_;
    for (Size i = cursor_; i + removed < len_; ++i) {
        line_[i] = line_[i + removed];
    }
    len_ -= removed;
    line_[len_] = '\0';
    redraw();
}

void Console::erase_to_start() noexcept {
    if (cursor_ == 0u) return;
    for (Size i = cursor_; i < len_; ++i) {
        line_[i - cursor_] = line_[i];
    }
    len_ -= cursor_;
    cursor_ = 0u;
    line_[len_] = '\0';
    redraw();
}

void Console::erase_word() noexcept {
    if (cursor_ == 0u) return;
    Size p = cursor_;
    while (p > 0u && line_[p - 1u] == ' ') --p;
    while (p > 0u && line_[p - 1u] != ' ') --p;
    const Size removed = cursor_ - p;
    if (removed == 0u) return;
    for (Size i = p; i + removed < len_; ++i) {
        line_[i] = line_[i + removed];
    }
    cursor_ = p;
    len_ -= removed;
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

void Console::history_save_current() noexcept {
    if (!in_history_ || history_index_ >= history_count_) return;
    char* dst = history_[history_index_];
    Size i = 0u;
    while (i < len_ && (i + 1u) < kLineMax) {
        dst[i] = line_[i];
        ++i;
    }
    dst[i] = '\0';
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
        history_save_current();
        --history_index_;
    } else {
        history_save_current();
        return;
    }
    history_load(history_index_);
    redraw();
}

void Console::history_next() noexcept {
    if (!in_history_) return;
    history_save_current();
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

    // Разделители — пробел и табуляция (как в has_confirmation_flag).
    // Конец последнего слова без хвостовых разделителей и его начало.
    Size token_end = len_;
    while (token_end > 0u && is_separator(line_[token_end - 1u])) --token_end;
    Size word_start = token_end;
    while (word_start > 0u && !is_separator(line_[word_start - 1u])) --word_start;
    const bool trailing_sep = token_end < len_;

    // Первое слово строки — имя команды, аргументы начинаются после него.
    Size cmd_start = 0u;
    while (cmd_start < len_ && is_separator(line_[cmd_start])) ++cmd_start;
    Size cmd_end = cmd_start;
    while (cmd_end < len_ && !is_separator(line_[cmd_end])) ++cmd_end;
    const bool args_context = trailing_sep || word_start > cmd_end;

    if (!args_context) {
        // Первое слово — имя команды.
        const Size prefix_len = token_end - word_start;
        Size matches = 0u;
        const char* only = nullptr;
        Size only_len = 0u;
        for (Size t = 0u; t < table_count_; ++t) {
            const Command* table = tables_[t];
            for (Size i = 0u; i < table_counts_[t]; ++i) {
                const char* name = table[i].name;
                if (name == nullptr) continue;
                const Size nl = text_len(name, kLineMax);
                if (nl < prefix_len ||
                    !starts_with(name, line_ + word_start, prefix_len)) continue;
                ++matches;
                only = name;
                only_len = nl;
            }
        }
        if (matches == 0u) return;
        if (matches == 1u) {
            if (word_start + only_len + 1u >= kLineMax) return;
            for (Size i = 0u; i < only_len; ++i) {
                line_[word_start + i] = only[i];
            }
            line_[word_start + only_len] = ' ';
            len_ = word_start + only_len + 1u;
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
                if (nl < prefix_len ||
                    !starts_with(name, line_ + word_start, prefix_len)) continue;
                write(name);
                write("  ");
            }
        }
        write("\r\n");
        redraw();
        return;
    }

    // Аргументы: подсказка args_hint команды, только если она известна.
    // Команда — первое слово строки, даже если перед ней/после неё лишние
    // пробелы или табуляции (иначе двойной пробел ломал поиск).
    const Command* cmd = find(line_ + cmd_start, cmd_end - cmd_start);
    if (cmd == nullptr || cmd->args_hint == nullptr) return;
    const Size arg_start = trailing_sep ? len_ : word_start;
    const Size prefix_len = trailing_sep ? 0u : (token_end - word_start);

    const char* hint = cmd->args_hint;
    Size matches = 0u;
    const char* only = nullptr;
    Size only_len = 0u;
    const char* p = hint;
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '\0') break;
        const char* word = p;
        while (*p != '\0' && *p != ' ' && *p != '\t') ++p;
        const Size wl = static_cast<Size>(p - word);
        if (wl < prefix_len ||
            !starts_with(word, line_ + arg_start, prefix_len)) continue;
        ++matches;
        only = word;
        only_len = wl;
    }
    if (matches == 0u) return;

    if (matches == 1u) {
        const Size insert = trailing_sep ? len_ : word_start;
        if (insert + only_len + 1u >= kLineMax) return;
        for (Size i = 0u; i < only_len; ++i) line_[insert + i] = only[i];
        line_[insert + only_len] = ' ';
        len_ = insert + only_len + 1u;
        cursor_ = len_;
        line_[len_] = '\0';
        if (echo_) redraw();
        return;
    }

    if (!echo_) return;
    write("\r\n");
    p = hint;
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '\0') break;
        const char* word = p;
        while (*p != '\0' && *p != ' ' && *p != '\t') ++p;
        const Size wl = static_cast<Size>(p - word);
        if (wl < prefix_len ||
            !starts_with(word, line_ + arg_start, prefix_len)) continue;
        for (Size i = 0u; i < wl; ++i) {
            const char one[2] = {word[i], '\0'};
            write(one);
        }
        write("  ");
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
        const Size next = next_cp(line_, cursor_, len_);
        if (next > cursor_) {
            const Size cols = cp_columns(line_ + cursor_, next - cursor_);
            cursor_ = next;
            if (echo_) {
                write("\x1b[");
                write_u32(static_cast<uint32_t>(cols));
                write("C");
            }
        }
    } else if (final == 'D') {
        const Size prev = prev_cp(line_, cursor_);
        if (prev < cursor_) {
            const Size cols = cp_columns(line_ + prev, cursor_ - prev);
            cursor_ = prev;
            if (echo_) {
                write("\x1b[");
                write_u32(static_cast<uint32_t>(cols));
                write("D");
            }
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
    while (*p == ' ' || *p == '\t') ++p;
    if (*p == '\0') return;

    const char* name = p;
    while (*p != '\0' && *p != ' ' && *p != '\t') ++p;
    const Size name_len = static_cast<Size>(p - name);

    while (*p == ' ' || *p == '\t') ++p;
    const char* args = p;

    const Command* cmd = find(name, name_len);
    if (cmd == nullptr) {
        write("unknown command: ");
        char tmp[Console::kLineMax];
        Size n = 0u;
        while (n < name_len && n + 1u < sizeof(tmp)) {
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
        while (n < name_len && n + 1u < sizeof(tmp)) {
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
        while (n < name_len && n + 1u < sizeof(tmp)) {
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
    if (write_ == nullptr || text == nullptr) return;

    // Терминалы ожидают CRLF: каждая одиночная '\n' превращается в "\r\n",
    // уже готовые "\r\n" и разбитые между вызовами пары не дублируются.
    char buf[128];
    Size n = 0u;
    for (const char* p = text; *p != '\0'; ++p) {
        if (n + 2u >= sizeof(buf)) {
            buf[n] = '\0';
            write_(write_ctx_, buf);
            n = 0u;
        }
        if (*p == '\n' && !last_cr_) buf[n++] = '\r';
        buf[n++] = *p;
        last_cr_ = (*p == '\r');
    }
    if (n > 0u) {
        buf[n] = '\0';
        write_(write_ctx_, buf);
    }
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
    // 64-битное деление дорогое, но shell — не горячий путь.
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
