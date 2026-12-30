// IPC: MessageQueue, Mailbox, EventFlags, WorkQueue, log, shell, статистика и round-robin.
#include "os/core/ipc/event_flags.hpp"
#include "os/core/ipc/mailbox.hpp"
#include "os/core/ipc/message_queue.hpp"
#include "os/core/memory/memory_manager.hpp"
#include "os/core/primitives/mutex.hpp"
#include "os/core/task/sheduler.hpp"
#include "os/core/work/work_queue.hpp"
#include "os/log/log.hpp"
#include "os/shell/shell.hpp"
#include "board.hpp"
#include "boards/common/shell_board.hpp"
#include "os/shell/shell_diag.hpp"
#include "os/shell/shell_ota.hpp"
#include "os/time/deferred_timer.hpp"
#include "os/shell/shell_watchdog.hpp"

#include <cstdio>
#include <cstdint>
#include <cstring>

// Под ASan/UBSan кадры стека раздуваются красными зонами, поэтому замер
// глубины стека через адреса локальных переменных там недостоверен.
#if defined(__has_feature)
#  if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#    define MCFRAME_TEST_STACK_PROBE 0
#  endif
#endif
#ifndef MCFRAME_TEST_STACK_PROBE
#  if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#    define MCFRAME_TEST_STACK_PROBE 0
#  else
#    define MCFRAME_TEST_STACK_PROBE 1
#  endif
#endif

namespace {

int g_failed = 0;
int g_total  = 0;

void check(const char* what, bool ok) {
    ++g_total;
    if (!ok) ++g_failed;
    (void)std::printf("  [%s] %s\n", ok ? "OK  " : "FAIL", what);
}

template <typename T>
void check_eq(const char* what, T got, T expected) {
    const bool ok = (got == expected);
    ++g_total;
    if (!ok) ++g_failed;
    (void)std::printf("  [%s] %-52s got=%lld expected=%lld\n",
                      ok ? "OK  " : "FAIL", what,
                      static_cast<long long>(got),
                      static_cast<long long>(expected));
}

bool contains(const char* hay, const char* needle) {
    return hay != nullptr && needle != nullptr &&
           std::strstr(hay, needle) != nullptr;
}

unsigned count_substr(const char* hay, const char* needle) {
    unsigned count = 0u;
    if (hay == nullptr || needle == nullptr || needle[0] == '\0') return 0u;
    for (const char* p = hay; (p = std::strstr(p, needle)) != nullptr;
         p += std::strlen(needle)) {
        ++count;
    }
    return count;
}

void body(void*) noexcept {}

#if MCFRAME_TEST_HOOKS
struct BlockCtx {
    embed::MessageQueue<uint32_t, 2>* q = nullptr;
    embed::EventFlags* ef = nullptr;
    embed::Mailbox<uint32_t>* mb = nullptr;
    embed::scheduler* s = nullptr;
    uint32_t mode = 0u;
};

void block_hook(void* arg) noexcept {
    auto* c = static_cast<BlockCtx*>(arg);
    switch (c->mode) {
        case 0u: (void)c->q->push_from_isr(42u); break;
        case 1u: c->s->advance_ticks(1u); break;
        case 2u: c->ef->set_from_isr(0x1u); break;
        case 3u: c->mb->post_from_isr(7u); break;
        default: break;
    }
}
#endif

embed::task g_main;
embed::task g_peer;
uint32_t    g_main_stack[96];
uint32_t    g_peer_stack[96];

void test_stats_round_robin() {
    (void)std::puts("stats / round-robin:");

    using embed::Status;
    using embed::scheduler;

    check("memory init", embed::g_memory_manager.init(4096u, 512u) == Status::Ok);
    scheduler& s = scheduler::instance();
    check("scheduler init", s.init() == Status::Ok);

    check("main init", g_main.init(&body, nullptr, "main", 96u, 5u) == Status::Ok);
    check("add main", s.add_task(&g_main, g_main_stack, 96u));
    check("start", s.start() == Status::Ok);
    check("main current", s.current_task() == &g_main);

    check("peer init", g_peer.init(&body, nullptr, "peer", 96u, 5u) == Status::Ok);
    check("add peer", s.add_task(&g_peer, g_peer_stack, 96u));

    embed::TaskHandler snap[embed::kMaxTasks + 1u]{};
    const embed::Size n = s.task_snapshot(snap, embed::kMaxTasks + 1u);
    check("snapshot: main+peer+idle", n == 3u);

    const uint64_t rt_before = g_main.runtime_ticks();
    const embed::Size sw_before = s.switch_requests();

    s.set_time_slice(1u);
    s.tick();
    check("тик учёл runtime текущей задачи",
          g_main.runtime_ticks() == rt_before + 1u);
    check("round-robin запросил переключение", s.switch_requests() > sw_before);
    check("main вытеснен в ready", g_main.state() == embed::task_state::suspended);

    s.context_switch();
    check("после context_switch текущая — peer", s.current_task() == &g_peer);
    check("peer получил диспетчеризацию", g_peer.switches() >= 1u);

    s.set_time_slice(0u);
    check("remove peer", s.remove_task(&g_peer) == Status::Ok);
    s.context_switch();
    check("main снова текущая", s.current_task() == &g_main);
}

#if MCFRAME_TEST_HOOKS
struct PiHookCtx {
    embed::scheduler* s = nullptr;
    embed::task* owner = nullptr;
    embed::task* waiter = nullptr;
    uint32_t owner_after_set = 0u;
    bool raise_waiter = false;
    bool lower_owner = false;
    uint32_t new_priority = 0u;
};

void pi_block_hook(void* arg) noexcept {
    auto* c = static_cast<PiHookCtx*>(arg);
    if (c->raise_waiter) {
        (void)c->s->set_priority(c->waiter, c->new_priority);
        c->owner_after_set = c->owner->priority();
    } else if (c->lower_owner) {
        (void)c->s->set_priority(c->owner, c->new_priority);
        c->owner_after_set = c->owner->priority();
    }
    // Двигаем тик: ожидающий выходит по таймауту, тест не должен зависнуть.
    c->s->advance_ticks(1u);
}
#endif

// PI: смена приоритета ожидающего/владельца пересчитывает наследование, а
// восстановление идёт по текущей базе, а не по устаревшему saved_*.
void test_mutex_priority_inheritance() {
#if MCFRAME_TEST_HOOKS
    (void)std::puts("mutex PI / set_priority:");

    using embed::Status;
    using embed::TaskHandler;
    using embed::mutex;
    using embed::scheduler;
    using embed::task;

    scheduler& s = scheduler::instance();
    TaskHandler owner = s.current_task();
    check("есть текущая задача-владелец", owner != nullptr);
    if (owner == nullptr) return;

    check("owner base = 4", s.set_priority(owner, 4u) == Status::Ok);
    mutex m;
    check("owner захватил m", m.lock() == Status::Ok);

    static task waiter;
    static uint32_t waiter_stack[96];
    waiter.reset();
    check("waiter prio2 init",
          waiter.init(&body, nullptr, "pi_waiter", 96u, 2u) == Status::Ok);
    check("add waiter", s.add_task(&waiter, waiter_stack, 96u));

    s.context_switch();
    check("waiter стал текущим", s.current_task() == &waiter);

    // (a) Ожидающий поднят 2 -> 1, пока стоит в очереди мьютекса.
    PiHookCtx ctx{};
    ctx.s = &s;
    ctx.owner = owner;
    ctx.waiter = &waiter;
    ctx.raise_waiter = true;
    ctx.new_priority = 1u;
    s.set_block_hook(&pi_block_hook, &ctx);
    const Status st = m.lock(1u);
    s.set_block_hook(nullptr, nullptr);

    check("lock(1) завершился по таймауту", st == Status::Timeout);
    check_eq<unsigned long long>("владелец унаследовал новый приоритет 1",
                                 ctx.owner_after_set, 1ull);
    check_eq<unsigned long long>("после таймаута владелец вернулся к базе",
                                 owner->priority(), owner->base_priority());
    check_eq<unsigned long long>("база владельца осталась 4",
                                 owner->base_priority(), 4ull);
    check_eq<unsigned long long>("приоритет ожидающего 1",
                                 waiter.priority(), 1ull);

    (void)s.remove_task(&waiter);
    s.context_switch();
    check("owner снова текущая", s.current_task() == owner);
    m.unlock();
    check("m освобождён", !m.locked());

    // (b) set_priority(владелец, 2) при активном ceiling: восстановление на 2, не 5.
    check("owner base = 5", s.set_priority(owner, 5u) == Status::Ok);
    mutex mceil(false, 3u);
    check("owner захватил mceil", mceil.lock() == Status::Ok);
    check_eq<unsigned long long>("ceiling поднял владельца до 3",
                                 owner->priority(), 3ull);
    check("set_priority(owner, 2) при ceiling",
          s.set_priority(owner, 2u) == Status::Ok);
    check_eq<unsigned long long>("действующий приоритет 2",
                                 owner->priority(), 2ull);
    mceil.unlock();
    check_eq<unsigned long long>("unlock восстановил текущую базу 2",
                                 owner->priority(), 2ull);
    check_eq<unsigned long long>("база владельца 2",
                                 owner->base_priority(), 2ull);

    // (c) set_priority(владелец, 2) при активном boost от ожидающего 1.
    check("owner base = 5 для boost", s.set_priority(owner, 5u) == Status::Ok);
    mutex mboost;
    check("owner захватил mboost", mboost.lock() == Status::Ok);

    static task waiter2;
    static uint32_t waiter2_stack[96];
    waiter2.reset();
    check("waiter2 prio1 init",
          waiter2.init(&body, nullptr, "pi_waiter2", 96u, 1u) == Status::Ok);
    check("add waiter2", s.add_task(&waiter2, waiter2_stack, 96u));
    s.context_switch();
    check("waiter2 стал текущим", s.current_task() == &waiter2);

    PiHookCtx ctx2{};
    ctx2.s = &s;
    ctx2.owner = owner;
    ctx2.waiter = &waiter2;
    ctx2.lower_owner = true;
    ctx2.new_priority = 2u;
    s.set_block_hook(&pi_block_hook, &ctx2);
    const Status st2 = mboost.lock(1u);
    s.set_block_hook(nullptr, nullptr);

    check("mboost lock(1) по таймауту", st2 == Status::Timeout);
    check_eq<unsigned long long>("boost от ожидающего 1 сохранён после set_priority",
                                 ctx2.owner_after_set, 1ull);
    check_eq<unsigned long long>("таймаут восстановил текущую базу 2",
                                 owner->priority(), 2ull);
    check_eq<unsigned long long>("база владельца 2 (boost)",
                                 owner->base_priority(), 2ull);

    (void)s.remove_task(&waiter2);
    s.context_switch();
    check("owner снова текущая после waiter2", s.current_task() == owner);
    mboost.unlock();
    check("mboost освобождён", !mboost.locked());

    check("вернуть owner base 5", s.set_priority(owner, 5u) == Status::Ok);
#endif
}

void test_blocking_ipc() {
#if MCFRAME_TEST_HOOKS
    (void)std::puts("blocking ipc:");

    embed::scheduler& s = embed::scheduler::instance();
    embed::MessageQueue<uint32_t, 2> q;
    embed::EventFlags ef;
    embed::Mailbox<uint32_t> mb;

    BlockCtx ctx{};
    ctx.q = &q;
    ctx.ef = &ef;
    ctx.mb = &mb;
    ctx.s = &s;
    s.set_block_hook(&block_hook, &ctx);

    uint32_t v = 0u;
    ctx.mode = 0u;
    check("pop просыпается от push из ISR",
          q.pop(v, 50u) == embed::Status::Ok && v == 42u);
    // На mock переключения нет: после пробуждения задача остаётся ready — возвращаем её на ядро.
    s.context_switch();

    ctx.mode = 1u;
    check("pop возвращает Timeout по абсолютному сроку",
          q.pop(v, 1u) == embed::Status::Timeout);
    s.context_switch();

    ctx.mode = 2u;
    check("EventFlags::wait видит set из ISR",
          ef.wait(0x1u, false, true, 50u) == embed::Status::Ok);
    check("... и сбрасывает бит", !ef.any(0x1u));
    s.context_switch();

    ctx.mode = 3u;
    check("Mailbox::pend просыпается от post_from_isr",
          mb.pend(v, 50u) == embed::Status::Ok && v == 7u);
    s.context_switch();

    s.set_block_hook(nullptr, nullptr);
    check("хук снят", true);
#endif
}

uint32_t timer_calls = 0u;

void timer_cb(void*) noexcept {
    ++timer_calls;
}

void test_deferred_timer() {
    (void)std::puts("deferred timer:");

    static embed::WorkQueue<2> wq;
    static uint32_t stack[64];
    check("workqueue start", wq.start("dt", stack, 64u, 5u) == embed::Status::Ok);

    embed::config::OsTimer::Config cfg{};
    check("timer init", embed::config::OsTimer::Init(cfg) == embed::Status::Ok);

    embed::DeferredTimer<2> dt;
    check("create", dt.create(wq, 10u, true, &timer_cb) == embed::Status::Ok);
    check("created", dt.created());
    check("remove", dt.remove() == embed::Status::Ok);
    check("removed", !dt.created());

    // Обычное срабатывание: таймер кладёт работу, воркер исполняет.
    {
        embed::DeferredTimer<2> normal;
        check("create normal", normal.create(wq, 10u, true, &timer_cb) == embed::Status::Ok);
        check("start normal", normal.start() == embed::Status::Ok);
        for (unsigned i = 0u; i < 20u && wq.empty(); ++i) {
            embed::config::OsTimer::TickIsr();
        }
        check("таймер поставил работу", wq.size() == 1u);
        check("работа исполняет callback", wq.run_one() && timer_calls == 1u);
        check("remove normal", normal.remove() == embed::Status::Ok);
    }

    // Регресс B9: remove() не дренирует очередь; запоздавший invoke освобождает ссылку и не зовёт callback.
    {
        embed::DeferredTimer<2> doomed;
        check("create doomed", doomed.create(wq, 10u, true, &timer_cb) == embed::Status::Ok);
        check("start doomed", doomed.start() == embed::Status::Ok);
        for (unsigned i = 0u; i < 20u && wq.empty(); ++i) {
            embed::config::OsTimer::TickIsr();
        }
        check("doomed: работа в очереди", wq.size() == 1u);
        check("doomed: remove", doomed.remove() == embed::Status::Ok);
        check("doomed: remove не трогает чужую работу", wq.size() == 1u);
    }
    check("doomed: запоздавший invoke исполнен",
          wq.run_one() && timer_calls == 1u);

    // Цикл create/fire/remove/run_one не должен исчерпать пул состояний (kMaxStates).
    bool reused = true;
    for (unsigned i = 0u; i < 10u; ++i) {
        embed::DeferredTimer<2> tmp;
        reused = reused && tmp.create(wq, 10u, false, &timer_cb) == embed::Status::Ok;
        reused = reused && tmp.start() == embed::Status::Ok;
        for (unsigned t = 0u; t < 20u && wq.empty(); ++t) {
            embed::config::OsTimer::TickIsr();
        }
        reused = reused && wq.size() == 1u;
        reused = reused && tmp.remove() == embed::Status::Ok;
        reused = reused && wq.size() == 1u;
        reused = reused && wq.run_one();
    }
    check("doomed: State переиспользуется после запоздавших invoke", reused);
    check("doomed: callback не вызван", timer_calls == 1u);
}

void test_message_queue() {
    (void)std::puts("message queue:");
    using embed::MessageQueue;

    MessageQueue<uint32_t, 2> q;
    check("push 1", q.push(1u) == embed::Status::Ok);
    check("push 2", q.push(2u) == embed::Status::Ok);
    check_eq<unsigned>("size 2", static_cast<unsigned>(q.size()), 2u);
    check("queue full", q.full());
    check("try_push на полной — false", !q.try_push(3u));

    uint32_t v = 0u;
    check("try_pop -> 1", q.try_pop(v) && v == 1u);
    check("push 3 после pop", q.push(3u) == embed::Status::Ok);
    check("try_pop -> 2", q.try_pop(v) && v == 2u);
    check("try_pop -> 3", q.try_pop(v) && v == 3u);
    check("queue empty", q.empty());

    check("push_from_isr", q.push_from_isr(7u));
    check("pop_from_isr", q.pop_from_isr(v) && v == 7u);
    check("empty after ISR", q.empty());

    // T не обязан быть default-constructible: хранилище сырое.
    struct NoDefault {
        explicit NoDefault(uint32_t x) noexcept : value(x) {}
        NoDefault(const NoDefault&) = default;
        NoDefault& operator=(const NoDefault&) = default;
        uint32_t value;
    };
    MessageQueue<NoDefault, 2> qnd;
    check("push NoDefault", qnd.push(NoDefault(55u)) == embed::Status::Ok);
    NoDefault out(0u);
    check("pop NoDefault", qnd.pop(out) == embed::Status::Ok && out.value == 55u);
}

void test_mailbox() {
    (void)std::puts("mailbox:");
    using embed::Mailbox;

    Mailbox<uint32_t> mb;
    mb.post(1u);
    check("has value", mb.has_value());
    mb.post(2u);
    uint32_t v = 0u;
    check("mailbox хранит последнее", mb.try_pend(v) && v == 2u);
    check("после pend пусто", !mb.has_value());

    mb.post(3u);
    check("pend -> 3", mb.pend(v) == embed::Status::Ok && v == 3u);
    mb.post_from_isr(9u);
    check("post_from_isr -> 9", mb.try_pend(v) && v == 9u);

    mb.post(11u);
    check("peek не забирает", mb.peek(v) && v == 11u && mb.has_value());
    mb.clear();
    check("clear", !mb.has_value());
}

void test_event_flags() {
    (void)std::puts("event flags:");
    using embed::EventFlags;

    EventFlags ef;
    ef.set(0x5u);
    check("any(0x1)", ef.any(0x1u));
    check("all(0x5)", ef.all(0x5u));

    check("wait any + clear", ef.wait(0x1u, false, true) == embed::Status::Ok);
    check("бит 0 снят", !ef.any(0x1u) && ef.any(0x4u));
    check("wait bit1", ef.wait(0x4u, false, true) == embed::Status::Ok);
    check_eq<unsigned>("flags пусты", ef.value(), 0u);

    ef.set(0x3u);
    check("wait all без очистки",
          ef.wait(0x3u, true, false) == embed::Status::Ok);
    check_eq<unsigned>("биты остались", ef.value(), 3u);

    ef.clear(0xFFu);
    ef.set_from_isr(0x8u);
    check("set_from_isr", ef.any(0x8u));
    check("wait(0) -> InvalidArg",
          ef.wait(0u) == embed::Status::InvalidArg);
}

void work_cb(void* arg) noexcept {
    auto* n = static_cast<uint32_t*>(arg);
    ++(*n);
}

void test_work_queue() {
    (void)std::puts("work queue:");
    using embed::WorkQueue;

    // Очередь и TCB переживают задачу-исполнитель (shell/ps её увидят).
    static WorkQueue<2> wq;
    uint32_t calls = 0u;

    check("post до start", wq.post(&work_cb, &calls));
    check("size 1", wq.size() == 1u);
    check("run_one", wq.run_one() && calls == 1u);
    check("empty", wq.empty());

    static uint32_t stack[96];
    check("start", wq.start("work", stack, 96u, 5u) == embed::Status::Ok);
    check("worker в ready", wq.worker_task()->is_ready() || wq.worker_task()->is_running());

    check("post", wq.post(&work_cb, &calls));
    check("post_from_isr", wq.post_from_isr(&work_cb, &calls));
    check("size 2", wq.size() == 2u);
    check("full", wq.full());
    check("post в полную — false", !wq.post(&work_cb, &calls));

    check("run_one 1", wq.run_one() && calls == 2u);
    check("run_one 2", wq.run_one() && calls == 3u);
    check("empty after run", wq.empty());
    check("null fn отклонён", !wq.post(nullptr));

#if MCFRAME_TEST_HOOKS
    // Регресс B8: post() между опустошением и ожиданием терялся: sleep() игнорировал wake_pending.
    embed::scheduler& s = embed::scheduler::instance();
    s.context_switch();
    check("воркер выбран текущим", s.current_task() == wq.worker_task());
    const uint32_t before = calls;
    check("post во время работы воркера", wq.post(&work_cb, &calls));
    check_eq<unsigned>("... работа лежит в очереди", wq.size(), 1u);
    wq.wait_for_work_for_test();
    const bool worker_still_running = wq.worker_task()->is_running();
    check("воркер не заснул при взведённом wake_pending",
          worker_still_running);
    if (!worker_still_running) (void)s.wakeup(wq.worker_task());
    check("работа исполняется после ожидания",
          wq.run_one() && calls == before + 1u);
    s.context_switch();
    check("main снова текущая", s.current_task() == &g_main);
#endif
}

void test_work_queue_task_table_exhausted() {
    (void)std::puts("work queue / exhausted task table:");

    using embed::Status;
    using embed::WorkQueue;
    using embed::scheduler;
    using embed::task;

    scheduler& s = scheduler::instance();

    // Занимаем все слоты учёта задач (idle, main и воркеры предыдущих тестов уже там).
    static task fillers[embed::kMaxTrackedTasks + 1u];
    static uint32_t filler_stacks[embed::kMaxTrackedTasks + 1u][96];
    embed::Size filled = 0u;
    for (embed::Size i = 0u; i < embed::kMaxTrackedTasks + 1u; ++i) {
        fillers[i].reset();
        if (fillers[i].init(&body, nullptr, "fill", 96u, 5u) != Status::Ok) break;
        if (!s.add_task(&fillers[i], filler_stacks[i], 96u)) break;
        ++filled;
    }
    check("таблица задач заполнена", filled > 0u);

    static WorkQueue<2> wq;
    static uint32_t stack[96];
    check("start при переполненной таблице — NoMemory",
          wq.start("fail_wq", stack, 96u, 5u) == Status::NoMemory);
    check("очередь не помечена запущенной", !wq.started());
    check("воркер не готов", !wq.worker_task()->is_ready());

    // Освобождаем один слот учёта — повторный start() обязан пройти.
    check("снять задачу-заполнитель", s.remove_task(&fillers[filled - 1u]) == Status::Ok);
    check("повторный start после отказа",
          wq.start("fail_wq", stack, 96u, 5u) == Status::Ok);
    check("очередь запущена", wq.started());
    check("воркер в ready", wq.worker_task()->is_ready() || wq.worker_task()->is_running());

    // Уборка: воркер очереди и оставшиеся заполнители.
    check("снять воркера", s.remove_task(wq.worker_task()) == Status::Ok);
    for (embed::Size i = 0u; i < filled; ++i) {
        if (i == (filled - 1u)) continue;
        (void)s.remove_task(&fillers[i]);
    }
    check("остались main и idle", s.task_count() <= 2u);
}

struct OutCtx {
    char  buf[4096] = {};
    embed::Size len = 0u;
};

// Стенд для проверки, что ps/log не держат большие массивы на стеке:
// колбэк writer снимает адрес локальной переменной на каждом выводе.
struct StackProbe {
    char  buf[2048] = {};
    embed::Size len = 0u;
    uintptr_t base = 0u;
    uintptr_t deepest = 0u;
};

void stack_probe_writer(void* ctx, const char* text) noexcept {
    auto* p = static_cast<StackProbe*>(ctx);
    if (p == nullptr || text == nullptr) return;
    volatile char marker = 0;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(&marker);
    const uintptr_t used = p->base > addr ? p->base - addr : addr - p->base;
    if (used > p->deepest) p->deepest = used;
    const embed::Size n = std::strlen(text);
    if ((p->len + n) >= sizeof(p->buf)) return;
    for (embed::Size i = 0u; i < n; ++i) p->buf[p->len + i] = text[i];
    p->len += n;
    p->buf[p->len] = '\0';
}

void out_writer(void* ctx, const char* text) noexcept {
    auto* o = static_cast<OutCtx*>(ctx);
    if (o == nullptr || text == nullptr) return;
    const embed::Size n = std::strlen(text);
    if ((o->len + n) >= sizeof(o->buf)) return;
    for (embed::Size i = 0u; i < n; ++i) o->buf[o->len + i] = text[i];
    o->len += n;
    o->buf[o->len] = '\0';
}

void test_log_shell() {
    (void)std::puts("log / shell:");

    embed::log::clear();
    embed::log::set_level(embed::log::Level::Debug);

    embed::log::write(embed::log::Level::Info, "TST", "hello");
    check_eq<unsigned>("log pending == 1",
          static_cast<unsigned>(embed::log::pending()), 1u);

    embed::log::Entry e{};
    check("log pop", embed::log::pop(e));
    check("log tag", std::strcmp(e.tag, "TST") == 0);
    check("log text", std::strcmp(e.text, "hello") == 0);

    embed::log::from_isr(embed::log::Level::Warn, "ISR", "tick");
    check_eq<unsigned>("ring после ISR",
          static_cast<unsigned>(embed::log::pending()), 1u);

    embed::log::set_level(embed::log::Level::Error);
    embed::log::write(embed::log::Level::Info, "TST", "hidden");
    check_eq<unsigned>("Info отфильтрован",
          static_cast<unsigned>(embed::log::pending()), 1u);
    embed::log::set_level(embed::log::Level::Debug);

    embed::log::write(embed::log::Level::Error, "TST", "boom");

    OutCtx out;
    embed::shell::Console sh;
    sh.init(&out_writer, &out);
    check("shell: встроенные команды", sh.command_count() >= 6u);

    sh.execute("help");
    check("help: есть ps", contains(out.buf, "ps -"));
    check("help: есть free", contains(out.buf, "free -"));

    sh.execute("ps");
    check("ps: заголовок", contains(out.buf, "prio/base"));
    check("ps: задача main", contains(out.buf, "main"));
    check("ps: idle", contains(out.buf, "idle"));

    // Длинное имя не должно сдвигать столбцы ps: колонка имени — 10 символов.
    static embed::task long_name_task;
    static uint32_t    long_name_stack[96];
    embed::scheduler&  sched = embed::scheduler::instance();
    const bool long_task_added =
        long_name_task.init(&body, nullptr, "long_name_example", 96u, 5u) ==
            embed::Status::Ok &&
        sched.add_task(&long_name_task, long_name_stack, 96u);
    check("ps: задача с длинным именем добавлена", long_task_added);
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("ps");
    check("ps: длинное имя усечено до 10 символов",
          contains(out.buf, "long_name_ ") &&
          !contains(out.buf, "long_name_e"));
    if (long_task_added) (void)sched.remove_task(&long_name_task);

    sh.execute("free");
    check("free: heap", contains(out.buf, "heap:"));
    check("free: largest", contains(out.buf, "largest="));
    check("free: fragmentation", contains(out.buf, "frag="));
    check("free: stack", contains(out.buf, "stack:"));

    sh.execute("stats");
    check("stats: ticks", contains(out.buf, "ticks="));
    check("stats: load", contains(out.buf, "load="));

    sh.execute("log");
    check("log command: сообщение", contains(out.buf, "boom"));
    check("log command: не разрушает кольцо",
          static_cast<unsigned>(embed::log::pending()) == 2u);
    check("log command: уровень и метка", contains(out.buf, "][ERR] TST: boom"));
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("log 1");
    check("log 1: только новое сообщение",
          contains(out.buf, "boom") && !contains(out.buf, "tick"));
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("log 0");
    check("log: ошибка аргумента", contains(out.buf, "usage: log"));
    check("log: кольцо всё ещё цело",
          static_cast<unsigned>(embed::log::pending()) == 2u);

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("version");
    check("version", contains(out.buf, "MCFrame"));
    check("version: схема образа", contains(out.buf, " image="));
    check("version: дата сборки", contains(out.buf, " built=") &&
          contains(out.buf, __DATE__));

    sh.execute("nope");
    check("unknown command", contains(out.buf, "unknown command"));

    // Строка через feed(): help + Enter.
    sh.feed('h');
    sh.feed('e');
    sh.feed('l');
    sh.feed('p');
    sh.feed('\n');
    check("feed исполняет строку", contains(out.buf, "commands:"));
}

void test_shell_ps_log_stack() {
    (void)std::puts("shell stack usage:");

    embed::log::set_level(embed::log::Level::Debug);
    embed::log::write(embed::log::Level::Info, "STK", "probe");

    StackProbe probe;
    embed::shell::Console sh;
    sh.init(&stack_probe_writer, &probe);

    volatile char base_marker = 0;
    probe.base = reinterpret_cast<uintptr_t>(&base_marker);
    sh.execute("ps");
    check("ps: вывод на месте", contains(probe.buf, "prio/base"));
    const uintptr_t ps_stack = probe.deepest;

    probe.len = 0u;
    probe.buf[0] = '\0';
    probe.deepest = 0u;
    volatile char base_marker_log = 0;
    probe.base = reinterpret_cast<uintptr_t>(&base_marker_log);
    sh.execute("log");
    check("log: вывод на месте", contains(probe.buf, "STK: probe"));
    const uintptr_t log_stack = probe.deepest;

    // До исправления ps держал на стеке Row[33] (на 64-битном хосте ~1.8 КБ)
    // и TaskHandler[33], а log — Entry[8] (~0.5 КБ). После выноса буферов в
    // статические на стеке остаются только кадры вызовов Console/write.
#if MCFRAME_TEST_STACK_PROBE
    check("ps: не держит снимок задач на стеке", ps_stack < 1400u);
    check("log: не держит копию кольца на стеке", log_stack < 1400u);
#else
    (void)ps_stack;
    (void)log_stack;
#endif
}

void test_optional_shell_commands() {
    (void)std::puts("optional shell commands:");

    OutCtx out;
    embed::shell::Console sh;
    sh.init(&out_writer, &out);

    embed::shell::add_watchdog_commands(sh);
    check("wd добавлена", sh.command_count() >= 7u);
    sh.execute("wd");
    check("wd печатает участников", contains(out.buf, "participants="));

    embed::shell::add_ota_commands(sh);
    check("ota добавлена", sh.command_count() >= 8u);
    sh.execute("ota");
    check("ota без init сообщает об этом", contains(out.buf, "not initialized"));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("ota activate 1");
    check("ota activate без --yes", contains(out.buf, "requires --yes"));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("ota activate 1 --yes");
    check("ota activate --yes без init", contains(out.buf, "not initialized"));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("ota activate 2 --yes");
    check("ota activate неверный слот", contains(out.buf, "usage: ota activate"));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("ota rollback");
    check("ota rollback без --yes", contains(out.buf, "requires --yes"));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.set_restricted(true);
    sh.execute("ota activate 1 --yes");
    check("ota activate запрещён в restricted", contains(out.buf, "denied") &&
          !contains(out.buf, "not initialized"));
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("ota rollback --yes");
    check("ota rollback запрещён в restricted", contains(out.buf, "denied") &&
          !contains(out.buf, "not initialized"));
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("ota status");
    check("ota status разрешён в restricted", !contains(out.buf, "denied") &&
          contains(out.buf, "not initialized"));
    sh.set_restricted(false);
}

void test_shell_line_endings() {
    (void)std::puts("shell line endings / overflow:");

    OutCtx out;
    embed::shell::Console sh;
    sh.init(&out_writer, &out);

    sh.feed('h');
    sh.feed('e');
    sh.feed('l');
    sh.feed('p');
    sh.feed('\r');
    check("CR исполняет строку", contains(out.buf, "commands:"));

    // CRLF — один перевод строки, без лишнего prompt.
    out.len = 0u;
    out.buf[0] = '\0';
    sh.feed('h');
    sh.feed('e');
    sh.feed('l');
    sh.feed('p');
    sh.feed('\r');
    sh.feed('\n');
    embed::Size prompt_count = 0u;
    for (embed::Size i = 0u; i + 1u < out.len; ++i) {
        if (out.buf[i] == '>' && out.buf[i + 1u] == ' ') ++prompt_count;
    }
    check("CRLF: один prompt", prompt_count == 1u);
    check("CRLF: команда исполнена", contains(out.buf, "commands:"));

    // Backspace стирает последний символ.
    out.len = 0u;
    out.buf[0] = '\0';
    sh.feed('h');
    sh.feed('e');
    sh.feed('l');
    sh.feed('x');
    sh.feed('\b');
    sh.feed('p');
    sh.feed('\n');
    check("backspace правит строку", contains(out.buf, "commands:"));
    check("backspace: опечатка не ушла", !contains(out.buf, "unknown"));

    // Переполнение: сообщение есть, усечённая команда не исполняется.
    out.len = 0u;
    out.buf[0] = '\0';
    for (unsigned i = 0u; i < embed::shell::Console::kLineMax + 5u; ++i) sh.feed('a');
    sh.feed('\n');
    check("overflow: есть сообщение", contains(out.buf, "line too long"));
    check("overflow: команда отброшена", !contains(out.buf, "unknown command"));

    out.len = 0u;
    out.buf[0] = '\0';
    for (unsigned i = 0u; i < embed::shell::Console::kLineMax + 5u; ++i) sh.feed('a');
    sh.feed('\r');
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("help");
    check("после overflow консоль работает", contains(out.buf, "commands:"));
}

void cmd_table_dummy(embed::shell::Console&, const char*) noexcept {}

void test_shell_command_tables() {
    (void)std::puts("shell command tables:");

    OutCtx out;
    embed::shell::Console sh;
    sh.init(&out_writer, &out);
    static const embed::shell::Command dummy[] = {
        {"dummy", "test command", &cmd_table_dummy},
    };
    for (embed::Size i = 1u; i < embed::shell::Console::kMaxTables; ++i) {
        check("таблица команд добавлена", sh.add(dummy, 1u));
    }
    const embed::Size count = sh.command_count();
    out.len = 0u;
    out.buf[0] = '\0';
    check("таблица сверх лимита отклонена", !sh.add(dummy, 1u));
    check("отказ регистрации сообщён",
          contains(out.buf, "command table limit reached") &&
          contains(out.buf, "not registered"));
    check("счётчик команд не изменился", sh.command_count() == count);
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("dummy");
    check("ранее добавленная таблица работает", contains(out.buf, "unknown") == false);
}

void feed_text(embed::shell::Console& sh, const char* text) {
    while (*text != '\0') sh.feed(*text++);
}

unsigned g_noop_runs = 0u;
char g_capture_args[128] = {};

void cmd_noop(embed::shell::Console& c, const char*) noexcept {
    ++g_noop_runs;
    c.write("ran\n");
}

void cmd_capture(embed::shell::Console& c, const char* args) noexcept {
    embed::Size i = 0u;
    if (args != nullptr) {
        while (args[i] != '\0' && i + 1u < sizeof(g_capture_args)) {
            g_capture_args[i] = args[i];
            ++i;
        }
    }
    g_capture_args[i] = '\0';
    c.write("captured\n");
}

void test_shell_editor_extended() {
    (void)std::puts("shell editor extended:");

    OutCtx out;
    embed::shell::Console sh;
    sh.init(&out_writer, &out);
    static const embed::shell::Command cmds[] = {
        {"dummy", "test", &cmd_capture, 0u, "alpha alpine beta"},
        {"other", "test", &cmd_noop},
        {"привет", "utf8 test", &cmd_noop},
    };
    check("extended table", sh.add(cmds, 3u));

    // UTF-8: набор, курсор и backspace по символам, не по байтам.
    out.len = 0u;
    out.buf[0] = '\0';
    g_noop_runs = 0u;
    feed_text(sh, "привет");
    check("utf8: эхо", contains(out.buf, "привет"));
    feed_text(sh, "\x1b[D\x1b[D");
    sh.feed('\b');
    feed_text(sh, "в");
    sh.feed('\r');
    check("utf8: команда исполнена", g_noop_runs == 1u &&
          !contains(out.buf, "unknown"));

    // Строка длиннее старых 63 символов исполняется целиком.
    char longname[81];
    for (unsigned i = 0u; i < 80u; ++i) longname[i] = 'v';
    longname[80] = '\0';
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, longname);
    sh.feed('\r');
    check("длинная строка 80 символов не усечена",
          contains(out.buf, "unknown command: ") &&
          contains(out.buf, longname));

    // ESC, затем Ctrl+C: прерывание не теряется в CSI-состоянии.
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "help");
    sh.feed(0x1b);
    sh.feed('[');
    sh.feed(0x03);
    check("ESC + Ctrl+C", contains(out.buf, "^C") &&
          !contains(out.buf, "commands:"));

    // Ctrl+A/E, Ctrl+U, Ctrl+W.
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "elp");
    sh.feed(0x01);
    feed_text(sh, "h");
    sh.feed(0x05);
    sh.feed('\r');
    check("ctrl+a/e", contains(out.buf, "commands:"));
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "junk");
    sh.feed(0x15);
    feed_text(sh, "help\r");
    check("ctrl+u", contains(out.buf, "commands:"));
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "help extra");
    sh.feed(0x17);
    sh.feed('\r');
    check("ctrl+w", contains(out.buf, "commands:") &&
          !contains(out.buf, "unknown"));

    // История: правка загруженной строки сохраняется при навигации.
    sh.clear_history();
    sh.reset_input();
    feed_text(sh, "help\r");
    feed_text(sh, "ps\r");
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "\x1b[A");
    sh.feed('\b');
    feed_text(sh, "\x1b[B\x1b[A");
    feed_text(sh, "s\r");
    check("history: правка сохраняется", contains(out.buf, "prio/base"));

    // История больше 4 записей.
    sh.clear_history();
    sh.reset_input();
    feed_text(sh, "help\rps\rfree\rstats\rlog\r");
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "\x1b[A\x1b[A\x1b[A\x1b[A\x1b[A");
    sh.feed('\r');
    check("history: 5 записей доступны", contains(out.buf, "commands:"));

    // Tab дополняет аргументы по args_hint и перечисляет совпадения.
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "dummy al");
    sh.feed('\t');
    check("tab args: список совпадений",
          contains(out.buf, "alpha") && contains(out.buf, "alpine"));
    feed_text(sh, "ph");
    sh.feed('\t');
    check("tab args: единственное совпадение",
          contains(out.buf, "dummy alpha "));
    sh.feed('\r');
    check("tab args: команда с аргументом",
          contains(g_capture_args, "alpha"));

    // Tab на пустом префиксе аргумента печатает args_hint, а не молчит.
    out.len = 0u;
    out.buf[0] = '\0';
    sh.reset_input();
    feed_text(sh, "dummy ");
    sh.feed('\t');
    check("tab args: пустой префикс печатает args_hint",
          contains(out.buf, "alpha") && contains(out.buf, "alpine") &&
          contains(out.buf, "beta"));
    sh.reset_input();

    // Двойные пробелы и Tab не ломают поиск команды/слова аргумента.
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "dummy  ");
    sh.feed('\t');
    check("tab args: двойной пробел перед пустым префиксом",
          contains(out.buf, "alpha") && contains(out.buf, "alpine"));
    sh.reset_input();
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "dummy  al");
    sh.feed('\t');
    check("tab args: двойной пробел перед словом",
          contains(out.buf, "alpha") && contains(out.buf, "alpine"));
    feed_text(sh, "ph");
    sh.feed('\t');
    check("tab args: двойной пробел сохраняется при дополнении",
          contains(out.buf, "dummy  alpha "));
    sh.reset_input();
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "  du");
    sh.feed('\t');
    check("tab: имя команды с ведущими пробелами",
          contains(out.buf, "  dummy "));
    sh.reset_input();

    // execute() считает Tab разделителем: имя и аргументы режутся по нему.
    g_capture_args[0] = '\0';
    sh.execute("dummy\tbeta");
    check("execute: Tab отделяет имя от аргумента",
          std::strcmp(g_capture_args, "beta") == 0);
    g_capture_args[0] = '\0';
    sh.execute("dummy  gamma");
    check("execute: двойной пробел пропускается", std::strcmp(g_capture_args, "gamma") == 0);
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("nope\tx");
    check("execute: имя команды не включает аргументы после Tab",
          contains(out.buf, "unknown command: nope") &&
          !contains(out.buf, "nope\tx"));

    // Tab в пустой строке по-прежнему перечисляет команды (включая builtins).
    out.len = 0u;
    out.buf[0] = '\0';
    sh.reset_input();
    sh.feed('\t');
    check("tab: пустая строка перечисляет команды",
          contains(out.buf, "help") && contains(out.buf, "dummy"));
}

unsigned g_danger_runs = 0u;

bool output_uses_crlf(const char* text) {
    if (text == nullptr) return true;
    for (embed::Size i = 0u; text[i] != '\0'; ++i) {
        if (text[i] == '\n' && (i == 0u || text[i - 1u] != '\r')) return false;
        if (text[i] == '\r' && text[i + 1u] == '\r' &&
            text[i + 2u] == '\n') return false;
    }
    return true;
}

void test_shell_crlf_output() {
    (void)std::puts("shell CRLF output:");

    OutCtx out;
    embed::shell::Console sh;
    sh.init(&out_writer, &out);

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("help");
    check("help: все переводы строк CRLF", output_uses_crlf(out.buf));
    check("help: contains CRLF", contains(out.buf, "commands:\r\n"));
    check("help: нет двойного CR", !contains(out.buf, "\r\r"));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("unknown_test");
    check("unknown: все переводы строк CRLF",
          output_uses_crlf(out.buf) && contains(out.buf, "\r\n"));

    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "help\r");
    check("feed: эхо и вывод CRLF", output_uses_crlf(out.buf));
    check("feed: нет \\r\\r\\n", !contains(out.buf, "\r\r\n"));
}

void test_board_shell_commands() {
    (void)std::puts("board shell commands:");

    board::init();
    OutCtx out;
    embed::shell::Console sh;
    sh.init(&out_writer, &out);
    board_shell::add_board_commands(sh);
    check("board: команды добавлены", sh.command_count() >= 9u);

    uint32_t v = 0u;
    check("parse_u32: обычное число", board_shell::parse_u32("42", v) && v == 42u);
    check("parse_u32: пробелы по краям",
          board_shell::parse_u32(" 12 ", v) && v == 12u);
    check("parse_u32: максимум",
          board_shell::parse_u32("4294967295", v) && v == 0xFFFFFFFFu);
    check("parse_u32: переполнение отклонено",
          !board_shell::parse_u32("4294967296", v));
    check("parse_u32: мусор отклонён", !board_shell::parse_u32("12x", v) &&
          !board_shell::parse_u32("", v));

    sh.execute("gpio led on");
    check("gpio: led on", contains(out.buf, "led=on"));
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("gpio led toggle");
    check("gpio: led toggle", contains(out.buf, "led=off"));
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("gpio ledfoo");
    check("gpio: ledfoo не считается led",
          contains(out.buf, "usage: gpio led|cs") &&
          !contains(out.buf, "led="));
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("gpio cson");
    check("gpio: cson не считается cs",
          contains(out.buf, "usage: gpio led|cs") &&
          !contains(out.buf, "cs="));
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("gpio cs on");
    check("gpio: cs on (active low)", contains(out.buf, "cs=low"));
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("gpio cs off");
    check("gpio: cs off", contains(out.buf, "cs=high"));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("spi");
    check("spi: без аргумента usage",
          contains(out.buf, "usage: spi") && !contains(out.buf, "spi: tx="));
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("spi abc");
    check("spi: нечисловой аргумент ошибка",
          contains(out.buf, "invalid byte") && !contains(out.buf, "spi: tx="));
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("spi 256");
    check("spi: 256 вне диапазона",
          contains(out.buf, "invalid byte") && !contains(out.buf, "spi: tx="));
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("spi 999999999999");
    check("spi: переполнение не превращается в 0",
          contains(out.buf, "invalid byte") && !contains(out.buf, "spi: tx="));
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("spi 165");
    check("spi: байт передан",
          contains(out.buf, "spi: tx=0x000000A5") &&
          contains(out.buf, "rx=0x000000A5") && contains(out.buf, " ok"));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("pwm 4294967296");
    check("pwm: переполнение отклонено", contains(out.buf, "usage: pwm"));
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("pwm 101");
    check("pwm: >100 отклонено", contains(out.buf, "usage: pwm"));
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("pwm 25");
    check("pwm: 25%", contains(out.buf, "pwm: duty=25%"));
}

void cmd_danger_test(embed::shell::Console& c, const char*) noexcept {
    ++g_danger_runs;
    c.write("danger-ran\n");
}

void test_dangerous_confirmation() {
    (void)std::puts("dangerous commands require --yes:");

    OutCtx out;
    embed::shell::Console sh;
    sh.init(&out_writer, &out);
    static const embed::shell::Command cmds[] = {
        {"boom", "test dangerous command", &cmd_danger_test,
         embed::shell::kCommandDangerous},
    };
    check("boom добавлена", sh.add(cmds, 1u));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("boom");
    check("без --yes отказ", contains(out.buf, "requires --yes"));
    check("без --yes не исполнена", g_danger_runs == 0u &&
          !contains(out.buf, "danger-ran"));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("boom --yesx");
    check("похожий флаг не подтверждает", g_danger_runs == 0u &&
          contains(out.buf, "requires --yes"));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("boom --yes");
    check("--yes исполняет", g_danger_runs == 1u &&
          contains(out.buf, "danger-ran"));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("reboot");
    check("reboot без --yes отказ", contains(out.buf, "requires --yes") &&
          !contains(out.buf, "rebooting"));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("reboot --yes");
    check("reboot возвращается, если reset() не сбросил",
          contains(out.buf, "rebooting") &&
          contains(out.buf, "reset returned"));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.help();
    check("help помечает --yes", contains(out.buf, "[requires --yes]"));
}

void test_shell_line_editor() {
    (void)std::puts("shell line editor:");

    OutCtx out;
    embed::shell::Console sh;
    sh.init(&out_writer, &out);

    // Эхо ввода.
    sh.feed('h');
    sh.feed('e');
    sh.feed('l');
    check("echo: ввод виден", contains(out.buf, "hel"));
    sh.feed('p');
    sh.feed('\r');
    check("echo: команда исполнена", contains(out.buf, "commands:"));

    // Стрелка влево и backspace в середине строки.
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "helpp");
    feed_text(sh, "\x1b[D");
    sh.feed('\b');
    sh.feed('\r');
    check("left + backspace: строка исправлена", contains(out.buf, "commands:"));

    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "helXp");
    feed_text(sh, "\x1b[D\x1b[D");
    feed_text(sh, "\x1b[3~");
    sh.feed('\r');
    check("delete под курсором", contains(out.buf, "commands:"));

    // Home/End и вставка в середину.
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "lp");
    feed_text(sh, "\x1b[H");
    feed_text(sh, "he");
    feed_text(sh, "\x1b[F");
    sh.feed('\r');
    check("home + вставка + end", contains(out.buf, "commands:"));

    // История: Up загружает последнюю команду, повторный Up — предыдущую.
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "help\r");
    feed_text(sh, "ps\r");
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "\x1b[A");
    sh.feed('\r');
    check("history: Up загружает ps", contains(out.buf, "prio/base"));

    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "\x1b[A\x1b[A");
    sh.feed('\r');
    check("history: два Up грузят help", contains(out.buf, "commands:"));

    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "fr");
    feed_text(sh, "\x1b[A\x1b[B");
    feed_text(sh, "ee");
    sh.feed('\r');
    check("history: Down возвращает черновик", contains(out.buf, "heap:"));

    // Tab: единственное совпадение дополняется и исполняется.
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "s");
    sh.feed('\t');
    check("tab: дополнение stats", contains(out.buf, "stats "));
    sh.feed('\r');
    check("tab: stats исполнен", contains(out.buf, "ticks="));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.feed('\t');
    check("tab: список help", contains(out.buf, "help"));
    check("tab: список reboot", contains(out.buf, "reboot"));
    check("tab: список не исполняет команду", !contains(out.buf, "unknown command"));

    // Ctrl+C очищает строку и не исполняет её.
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "help");
    sh.feed(0x03);
    check("ctrl+c: есть ^C", contains(out.buf, "^C"));
    check("ctrl+c: команда не исполнена", !contains(out.buf, "commands:"));
    feed_text(sh, "ps\r");
    check("ctrl+c: консоль работает", contains(out.buf, "prio/base"));

    out.len = 0u;
    out.buf[0] = '\0';
    for (unsigned i = 0u; i < embed::shell::Console::kLineMax + 5u; ++i) sh.feed('a');
    check("overflow: одно сообщение", count_substr(out.buf, "line too long") == 1u);
    check("overflow: сказано о сбросе", contains(out.buf, "command discarded"));
    // Backspace снимает переполнение и возвращает к редактированию.
    sh.feed('\b');
    sh.feed(0x03);
    check("overflow: backspace снимает переполнение",
          contains(out.buf, "^C") &&
          count_substr(out.buf, "line too long") == 1u);
    // Enter во время переполнения отбрасывает строку целиком.
    out.len = 0u;
    out.buf[0] = '\0';
    for (unsigned i = 0u; i < embed::shell::Console::kLineMax + 5u; ++i) sh.feed('a');
    sh.feed('\r');
    check("overflow: ничего не исполнено", !contains(out.buf, "unknown command"));
    out.len = 0u;
    out.buf[0] = '\0';
    feed_text(sh, "help\r");
    check("overflow: следующая команда работает", contains(out.buf, "commands:"));

    // История очищается явно (новый TCP-клиент её не наследует).
    out.len = 0u;
    out.buf[0] = '\0';
    sh.clear_history();
    sh.reset_input();
    feed_text(sh, "\x1b[A\x1b[A");
    sh.feed('\r');
    check("history: clear_history", !contains(out.buf, "commands:") &&
          !contains(out.buf, "prio/base"));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.set_echo(false);
    sh.feed('p');
    sh.feed('s');
    check("echo off: ввод не эхоится", out.len == 0u);
    sh.feed('\r');
    check("echo off: команда исполнена", contains(out.buf, "prio/base"));
    sh.set_echo(true);
    check("echo on: состояние", sh.echo());
}

struct DiagCtx {
    bool available = true;
    bool has_error = false;
    embed::Status error = embed::Status::Ok;
    const char* detail = nullptr;
};

bool fake_net_status(void* ctx, embed::shell::NetStatus& out) noexcept {
    auto* c = static_cast<DiagCtx*>(ctx);
    if (!c->available) {
        out.detail = c->detail;
        out.last_error = c->error;
        out.has_last_error = true;
        return false;
    }
    out.link = "up";
    out.iface = "eth0";
    out.dhcp = "bound";
    out.address = "192.0.2.10";
    out.gateway = "192.0.2.1";
    out.dns = "192.0.2.53";
    out.detail = c->detail;
    out.last_error = c->error;
    out.has_last_error = c->has_error;
    return true;
}

const char* fake_rtc_source(void*) noexcept { return "LSE"; }
const char* fake_wake_reason(void*) noexcept { return "RTC alarm"; }

void test_diagnostics_commands() {
    (void)std::puts("diagnostics commands:");

    OutCtx out;
    embed::shell::Console sh;
    sh.init(&out_writer, &out);
    embed::shell::add_diagnostics_commands(sh);
    check("diagnostics: команды добавлены", sh.command_count() >= 8u);

    sh.execute("power");
    check("power: состояние", contains(out.buf, "power: initialized="));
    check("power: RTC", contains(out.buf, "power: rtc backend="));
    check("power: wake reason", contains(out.buf, "power: last wake reason="));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("net status");
    check("net: без провайдера честно недоступен",
          contains(out.buf, "no status provider configured"));

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("net nope");
    check("net: неверная подкоманда", contains(out.buf, "usage: net status"));

    embed::rtc::SoftBackend soft;
    embed::rtc::WallClock::instance().attach(&soft);

    DiagCtx ctx;
    embed::shell::Diagnostics diag{};
    diag.ctx = &ctx;
    diag.net_status = &fake_net_status;
    diag.rtc_source = &fake_rtc_source;
    diag.wake_reason = &fake_wake_reason;
    embed::shell::set_diagnostics_provider(diag);

    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("power");
    check("power: backend RTC", contains(out.buf, "backend=soft"));
    check("power: источник RTC от провайдера", contains(out.buf, "source=LSE"));
    check("power: wake reason от провайдера",
          contains(out.buf, "last wake reason=RTC alarm"));

    ctx.has_error = true;
    ctx.error = embed::Status::Timeout;
    ctx.detail = "DHCP offer not received";
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("net status");
    check("net: link", contains(out.buf, "link=up"));
    check("net: DHCP", contains(out.buf, "dhcp=bound"));
    check("net: адрес", contains(out.buf, "address=192.0.2.10"));
    check("net: маршрут", contains(out.buf, "gateway=192.0.2.1"));
    check("net: DNS", contains(out.buf, "dns=192.0.2.53"));
    check("net: таймаут человекочитаемо",
          contains(out.buf, "timeout (no response from device)"));
    check("net: код статуса", contains(out.buf, "[code 4]"));
    check("net: detail", contains(out.buf, "DHCP offer not received"));

    ctx.available = false;
    ctx.error = embed::Status::Timeout;
    ctx.detail = "link down";
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("net status");
    check("net: unavailable", contains(out.buf, "net: status unavailable"));
    check("net: причина недоступности", contains(out.buf, "link down"));
    check("net: last error при отказе",
          contains(out.buf, "last error: timeout (no response from device)"));

    ctx.available = true;
    ctx.has_error = false;
    out.len = 0u;
    out.buf[0] = '\0';
    sh.execute("net");
    check("net без аргумента = net status", contains(out.buf, "link=up"));
    check("net: без ошибки не печатает last error",
          !contains(out.buf, "last error"));

    check("status_text: timeout", contains(embed::shell::status_text(embed::Status::Timeout),
                                           "timeout"));
    check("status_text: Ok", contains(embed::shell::status_text(embed::Status::Ok),
                                      "ok"));
    embed::rtc::WallClock::instance().attach(nullptr);
}

} // namespace

int main() {
    (void)std::puts("=== MCFrame P1 tests (ipc/shell) ===");
    test_stats_round_robin();
    test_mutex_priority_inheritance();
    test_blocking_ipc();
    test_message_queue();
    test_mailbox();
    test_event_flags();
    test_work_queue();
    test_work_queue_task_table_exhausted();
    test_deferred_timer();
    test_log_shell();
    test_shell_ps_log_stack();
    test_optional_shell_commands();
    test_shell_line_endings();
    test_shell_command_tables();
    test_shell_line_editor();
    test_shell_editor_extended();
    test_shell_crlf_output();
    test_board_shell_commands();
    test_dangerous_confirmation();
    test_diagnostics_commands();

    (void)std::printf("\n%d/%d проверок пройдено", g_total - g_failed, g_total);
    if (g_failed != 0) {
        (void)std::printf(", провалено: %d\n", g_failed);
        return 1;
    }
    (void)std::printf(" — все тесты пройдены\n");
    return 0;
}
