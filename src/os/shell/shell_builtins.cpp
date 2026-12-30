#if defined(__GNUC__)
#pragma GCC optimize("Os")
#endif
#include "shell.hpp"

#include "../core/memory/memory_manager.hpp"
#include "../core/task/sheduler.hpp"
#include "../log/log.hpp"
#include "../power/power.hpp"

#include <cstdint>

namespace {

using embed::Size;
using embed::Status;
using embed::TaskHandler;
using embed::task_state;

char state_char(task_state st) noexcept {
    switch (st) {
        case task_state::idle:      return 'I';
        case task_state::ready:     return 'R';
        case task_state::running:   return 'r';
        case task_state::suspended: return 'S';
        case task_state::sleeping:  return 's';
        case task_state::blocked:   return 'B';
        case task_state::done:      return 'D';
        default:                    return '?';
    }
}

Size text_length(const char* s) noexcept {
    Size n = 0u;
    while (s[n] != '\0') ++n;
    return n;
}

void write_spaces(embed::shell::Console& c, Size count) noexcept {
    while (count-- > 0u) c.write(" ");
}

void write_left(embed::shell::Console& c, const char* text, Size width) noexcept {
    const Size len = text_length(text);
    if (len > width) {
        // Имя длиннее колонки обрезается ровно до width, иначе оно сдвигает
        // следующие столбцы (ps ломает таблицу). Пишем по символу, чтобы не
        // заводить буфер на стеке shell-задачи.
        for (Size i = 0u; i < width; ++i) {
            const char one[2] = {text[i], '\0'};
            c.write(one);
        }
        return;
    }
    c.write(text);
    if (len < width) write_spaces(c, width - len);
}

void write_right(embed::shell::Console& c, uint64_t value, Size width) noexcept {
    char digits[20];
    Size count = 0u;
    do {
        digits[count++] = static_cast<char>('0' + (value % 10u));
        value /= 10u;
    } while (value != 0u);
    if (count < width) write_spaces(c, width - count);
    while (count > 0u) {
        const char one[2] = {digits[--count], '\0'};
        c.write(one);
    }
}

Size write_u32_text(uint32_t value, char* out) noexcept {
    char digits[10];
    Size count = 0u;
    do {
        digits[count++] = static_cast<char>('0' + (value % 10u));
        value /= 10u;
    } while (value != 0u);
    for (Size i = 0u; i < count; ++i) out[i] = digits[count - 1u - i];
    return count;
}

void cmd_help(embed::shell::Console& c, const char* /*args*/) noexcept {
    c.write("commands:\n");
    c.help();
}

void cmd_ps(embed::shell::Console& c, const char* /*args*/) noexcept {
    embed::scheduler& s = embed::scheduler::instance();

    // Копируем всё под одной блокировкой: после task_snapshot() задача может
    // быть удалена, и чтение её полей через TaskHandler было бы UAF.
    struct Row {
        char       name[16];
        task_state st;
        uint32_t   prio;
        uint32_t   base;
        uint64_t   runtime;
        uint32_t   switches;
        uint32_t   stack_free;
    };
    // Команды shell исполняются из задачи shell по одной, поэтому снимок
    // можно держать в статическом буфере: 33 строки + снимок указателей не
    // помещаются в стек задачи (аудит 2.5.1). Под Lock копируются поля, а не
    // только указатели: после снятия блокировки задача может быть удалена.
    static Row rows[embed::kMaxTasks + 1u];
    Size n = 0u;
    uint64_t total_ticks = 0u;
    {
        static TaskHandler tasks[embed::kMaxTasks + 1u];
        embed::Lock l;
        const Size count = s.task_snapshot(tasks, embed::kMaxTasks + 1u);
        total_ticks = s.tick_count();
        for (Size i = 0u; i < count; ++i) {
            TaskHandler t = tasks[i];
            if (t == nullptr) continue;
            Row& r = rows[n];
            const char* src = t->name() != nullptr ? t->name() : "?";
            Size k = 0u;
            while (src[k] != '\0' && (k + 1u) < sizeof(r.name)) {
                r.name[k] = src[k];
                ++k;
            }
            r.name[k] = '\0';
            r.st = t->state();
            r.prio = t->priority();
            r.base = t->base_priority();
            r.runtime = t->runtime_ticks();
            r.switches = t->switches();
            r.stack_free = static_cast<uint32_t>(
                embed::g_memory_manager.task_stack_high_water(t));
            ++n;
        }
    }

    c.write("name       st prio/base ticks       cpu% sw  stack_free\n");
    for (Size i = 0u; i < n; ++i) {
        const Row& r = rows[i];
        const uint32_t cpu = (total_ticks != 0u)
            ? static_cast<uint32_t>((r.runtime * 100u) / total_ticks)
            : 0u;

        write_left(c, r.name, 10u);
        c.write(" ");
        char st[2] = { state_char(r.st), '\0' };
        write_left(c, st, 2u);
        c.write(" ");
        char prio[24];
        Size pn = write_u32_text(r.prio, prio);
        prio[pn++] = '/';
        pn += write_u32_text(r.base, prio + pn);
        prio[pn] = '\0';
        write_left(c, prio, 9u);
        c.write(" ");
        write_right(c, r.runtime, 11u);
        c.write(" ");
        write_right(c, cpu, 4u);
        c.write(" ");
        write_right(c, r.switches, 2u);
        c.write("  ");
        write_right(c, r.stack_free, 10u);
        c.write("\n");
    }
}

void cmd_free(embed::shell::Console& c, const char* /*args*/) noexcept {
    using embed::g_memory_manager;
    c.write("heap:  total=");
    c.write_u32(static_cast<uint32_t>(g_memory_manager.heap_total()));
    c.write(" free=");
    const uint32_t free_bytes =
        static_cast<uint32_t>(g_memory_manager.heap_free_bytes());
    const uint32_t largest =
        static_cast<uint32_t>(g_memory_manager.heap_largest_free());
    c.write_u32(free_bytes);
    c.write(" largest=");
    c.write_u32(largest);
    c.write(" frag=");
    c.write_u32(free_bytes > largest
        ? static_cast<uint32_t>(((free_bytes - largest) * 100u) / free_bytes)
        : 0u);
    c.write("%");
    c.write(" used=");
    c.write_u32(static_cast<uint32_t>(g_memory_manager.heap_used()));
    c.write("\nstack: total=");
    c.write_u32(static_cast<uint32_t>(g_memory_manager.stack_pool_total()));
    c.write(" used=");
    c.write_u32(static_cast<uint32_t>(g_memory_manager.stack_pool_used()));
    c.write("\ntasks: ");
    c.write_u32(static_cast<uint32_t>(embed::scheduler::instance().task_count()));
    c.write("\n");
}

void cmd_stats(embed::shell::Console& c, const char* /*args*/) noexcept {
    using embed::power::Supervisor;
    embed::scheduler& s = embed::scheduler::instance();

    c.write("ticks=");
    c.write_u64(s.tick_count());
    c.write(" switches=");
    c.write_u32(static_cast<uint32_t>(s.switch_requests()));
    c.write("\n");

    const auto st = Supervisor::instance().stats();
    c.write("load=");
    c.write_u32(st.load_percent);
    c.write("% peak=");
    c.write_u32(st.peak_load_percent);
    c.write("% avg=");
    c.write_u32(st.avg_load_percent);
    c.write("% wfi=");
    c.write_u32(st.sleep_entries);
    c.write(" stop=");
    c.write_u32(st.deep_sleep_entries);
    c.write(" stop_ms=");
    c.write_u32(st.deep_sleep_ms);
    c.write("\n");
}

void cmd_log(embed::shell::Console& c, const char* args) noexcept {
    const char* p = args != nullptr ? args : "";
    while (*p == ' ' || *p == '\t') ++p;
    Size want = embed::log::kEntries;
    if (*p != '\0') {
        uint32_t n = 0u;
        const char* start = p;
        while (*p >= '0' && *p <= '9') {
            if (n > 100000u) break;
            n = n * 10u + static_cast<uint32_t>(*p - '0');
            ++p;
        }
        while (*p == ' ' || *p == '\t') ++p;
        if (p == start || *p != '\0' || n == 0u ||
            n > static_cast<uint32_t>(embed::log::kEntries)) {
            c.write("usage: log [1..");
            c.write_u32(static_cast<uint32_t>(embed::log::kEntries));
            c.write("]\n");
            return;
        }
        want = static_cast<Size>(n);
    }
    // Кольцо копируется в статический буфер: при 64 записях массив на стеке
    // занимал 4 КБ и не помещался в стек shell-задачи (аудит 2.5.1).
    static embed::log::Entry entries[embed::log::kEntries];
    const Size got = embed::log::peek(entries, embed::log::kEntries);
    if (got == 0u) {
        c.write("log: empty\n");
        return;
    }
    const Size start = got > want ? got - want : 0u;
    for (Size i = start; i < got; ++i) {
        const embed::log::Entry& e = entries[i];
        c.write("[");
        c.write_u32(e.tick);
        c.write("][");
        c.write(embed::log::level_name(e.level));
        c.write("] ");
        c.write(e.tag);
        c.write(": ");
        c.write(e.text);
        c.write("\n");
    }
}

void cmd_reboot(embed::shell::Console& c, const char* /*args*/) noexcept {
    const embed::platform::Ops& ops = embed::platform::ops();
    if (ops.reset == nullptr) {
        c.write("reboot: not supported\n");
        return;
    }
    c.write("rebooting...\n");
    ops.reset();
    c.write("reboot: reset returned\n");
}

void cmd_version(embed::shell::Console& c, const char* /*args*/) noexcept {
    // CMake может передать версию и схему образа; в локальной сборке без них
    // честно показываем dev/unknown вместо захардкоженной версии.
#if defined(MCFRAME_VERSION)
    constexpr const char* kVersion = MCFRAME_VERSION;
#else
    constexpr const char* kVersion = "dev";
#endif
#if defined(MCFRAME_IMAGE)
    constexpr const char* kImage = MCFRAME_IMAGE;
#else
    constexpr const char* kImage = "unknown";
#endif
    c.write("MCFrame ");
    c.write(kVersion);
    c.write(" image=");
    c.write(kImage);
    c.write(" built=");
    c.write(__DATE__);
    c.write(" ");
    c.write(__TIME__);
    c.write("\n");
}

} // namespace

namespace embed::shell {

namespace {
const Command kBuiltins[] = {
    {"help",   "list commands",                 &cmd_help},
    {"ps",     "tasks: state, prio, CPU, stack", &cmd_ps},
    {"free",   "heap/stack pool usage",         &cmd_free},
    {"stats",  "scheduler and power statistics", &cmd_stats},
    {"log",    "print recent log ring [n]",     &cmd_log},
    {"reboot", "reset the MCU",                 &cmd_reboot, kCommandDangerous},
    {"version", "print firmware version",       &cmd_version},
};
} // namespace

const Command* builtins(Size& count) noexcept {
    count = sizeof(kBuiltins) / sizeof(kBuiltins[0]);
    return kBuiltins;
}

} // namespace embed::shell
