// P0: аварийная отметка, очередь ожидания/PI, таймаут и сторожевой маркер стека.
// Mock без реального переключения: проверяется учётная часть (кого разбудят и с каким приоритетом).
#include "os/core/memory/memory_manager.hpp"
#include "os/core/primitives/mutex.hpp"
#include "os/core/primitives/semaphore.hpp"
#include "os/core/task/sheduler.hpp"
#include "os/fault/fault.hpp"
#include "arch/armv7m/frame.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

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

void body(void*) noexcept {}

void test_fault_record() {
    (void)std::puts("fault record:");

    embed::fault::clear();
    check("после clear() записи нет", embed::fault::last() == nullptr);
    check("... и was_fault_reset() == false", !embed::fault::was_fault_reset());

    embed::fault::Info info{};
    info.kind  = embed::fault::Kind::HardFault;
    info.pc    = 0x08001234u;
    info.lr    = 0x08005678u;
    info.psr   = 0x01000000u;
    info.sp    = 0x20001FF0u;
    info.r0    = 0x11111111u;
    info.r1    = 0x22222222u;
    info.r2    = 0x33333333u;
    info.r3    = 0x44444444u;
    info.r12   = 0x55555555u;
    info.cfsr  = 0x00000002u;
    info.hfsr  = 0x40000000u;
    info.mmfar = 0x20000000u;
    info.bfar  = 0x08000000u;
    info.task  = "blink";
    info.file  = "src/app.cpp";
    info.line  = 42u;
    info.tick  = 1234u;

    embed::fault::capture(info);

    const embed::fault::Record* r = embed::fault::last();
    check("запись сохранена", r != nullptr);
    if (r != nullptr) {
        check_eq<unsigned long long>("magic", r->magic,
                                     embed::fault::kMagic);
        check_eq<unsigned long long>("kind", r->kind,
                                     static_cast<unsigned long long>(
                                         embed::fault::Kind::HardFault));
        check_eq<unsigned long long>("pc", r->pc, 0x08001234ull);
        check_eq<unsigned long long>("lr", r->lr, 0x08005678ull);
        check_eq<unsigned long long>("cfsr", r->cfsr, 0x00000002ull);
        check_eq<unsigned long long>("tick", r->tick, 1234ull);
        check_eq<unsigned long long>("line", r->line, 42ull);
        check_eq<unsigned long long>("task", static_cast<unsigned long long>(r->task[0]),
                                     static_cast<unsigned long long>('b'));
        check("where — только имя файла", r->where[0] == 'a' && r->where[1] == 'p');
        check("crc заполнен", r->crc != 0u);
    }

    check("was_fault_reset() == true", embed::fault::was_fault_reset());
    check("init() после capture не портит запись",
          embed::fault::init() && embed::fault::last()->pc == 0x08001234u);

    // report() безопасен в любом состоянии (на mock печатает в stdout).
    embed::fault::report();

    embed::fault::clear();
    check("clear() стирает запись", embed::fault::last() == nullptr);
    check("после clear() was_fault_reset() == false",
          !embed::fault::was_fault_reset());

    // BKP-метка: .noinit потерян, но тип аварии остался.
    const embed::platform::Ops& ops = embed::platform::ops();
    check("watchdog note_write доступен",
          ops.watchdog != nullptr && ops.watchdog->note_write != nullptr);
    if (ops.watchdog != nullptr && ops.watchdog->note_write != nullptr) {
        const uint16_t note = static_cast<uint16_t>(
            embed::fault::kNoteMagic |
            static_cast<uint16_t>(embed::fault::Kind::BusFault));
        check("BKP-метка записана", ops.watchdog->note_write(
              embed::fault::kNoteIndex, note));
        check("init() восстанавливает тип из BKP", embed::fault::init());
        const embed::fault::Record* bkp = embed::fault::last();
        check("... и запись помечена bkp",
              bkp != nullptr && bkp->where[0] == 'b' && bkp->where[1] == 'k');
        check_eq<unsigned long long>("... kind == BusFault",
              bkp != nullptr ? bkp->kind : 0u,
              static_cast<unsigned long long>(embed::fault::Kind::BusFault));
    }
    embed::fault::clear();
    check("после BKP-теста запись снова пуста",
          embed::fault::last() == nullptr);

    check("kind_name(HardFault) корректен",
          embed::fault::kind_name(embed::fault::Kind::HardFault)[0] == 'H');
    check("MCFRAME_ASSERT(true) не срабатывает", (MCFRAME_ASSERT(true), true));
}

// Статическая проверка ассемблера PendSV: EXC_RETURN в LR должен попасть в
// стек ДО первого bl (bl пишет в LR адрес возврата и затирает EXC_RETURN).
void test_pendsv_exc_return() {
    (void)std::puts("pendsv exc_return:");

    const std::string self = __FILE__;
    const std::size_t slash = self.find_last_of('/');
    const std::string root =
        (slash == std::string::npos) ? std::string("..") : self.substr(0, slash) + "/..";
    std::ifstream in(root + "/src/arch/armv7m/context.cpp");
    check("context.cpp открыт", in.good());
    if (!in.good()) return;
    std::string src((std::istreambuf_iterator<char>(in)),
                    std::istreambuf_iterator<char>());
    const std::size_t start = src.find("void PendSV_Handler");
    const std::size_t end = src.find("void arch_start_first_task");
    check("PendSV_Handler найден", start != std::string::npos &&
                                   end != std::string::npos && end > start);
    if (start == std::string::npos || end == std::string::npos || end <= start) return;
    const std::string handler = src.substr(start, end - start);
    const std::size_t push = handler.find("push {r4, lr}");
    const std::size_t save = handler.find("bl   arch_save_context");
    const std::size_t sw = handler.find("bl   embed_pendsv_switch");
    const std::size_t pop = handler.find("pop  {r4, lr}");
    const std::size_t bx = handler.find("bx   lr");
    check("PendSV: push {r4, lr} найден", push != std::string::npos);
    check("PendSV: bl arch_save_context найден", save != std::string::npos);
    check("PendSV: push {r4, lr} ДО bl arch_save_context (EXC_RETURN сохранён)",
          push != std::string::npos && save != std::string::npos && push < save);
    check("PendSV: bl embed_pendsv_switch после сохранения кадра",
          sw != std::string::npos && save != std::string::npos && save < sw);
    check("PendSV: pop {r4, lr} после переключения",
          pop != std::string::npos && sw != std::string::npos && sw < pop);
    check("PendSV: возврат через bx lr (EXC_RETURN)",
          bx != std::string::npos && pop != std::string::npos && pop < bx);
}

// Статическая проверка: F4/G4 должны подключать ту же запись аварии, что и F1:
// разрешать отдельные исключения в SHCSR, иметь сильные обёртки с разбором
// фрейма и перекрывать слабые алиасы startup-файлов.
void test_f4g4_fault_capture_wired() {
    (void)std::puts("f4/g4 fault capture:");
    const std::string self = __FILE__;
    const std::size_t slash = self.find_last_of('/');
    const std::string root =
        (slash == std::string::npos) ? std::string("..") : self.substr(0, slash) + "/..";
    std::ifstream in(root + "/src/platforms/stm32f4g4/platform_ops.cpp");
    check("platform_ops.cpp F4/G4 открыт", in.good());
    if (!in.good()) return;
    const std::string src((std::istreambuf_iterator<char>(in)),
                          std::istreambuf_iterator<char>());
    check("F4/G4 включает обработку Fault", src.find("os/fault/fault.hpp") != std::string::npos);
    check("F4/G4 разрешает MemManage/BusFault/UsageFault",
          src.find("SCB_SHCSR_MEMFAULTENA_Msk") != std::string::npos &&
          src.find("SCB_SHCSR_BUSFAULTENA_Msk") != std::string::npos &&
          src.find("SCB_SHCSR_USGFAULTENA_Msk") != std::string::npos);
    check("F4/G4 разбирает фрейм исключения",
          src.find("decode_exception_frame") != std::string::npos &&
          src.find("embed::fault::capture") != std::string::npos &&
          src.find("embed::fault::report") != std::string::npos);
    check("F4/G4 имеет сильные HardFault/MemManage/BusFault/UsageFault",
          src.find("MCFRAME_FAULT_WRAPPER(HardFault_Handler, 0)") != std::string::npos &&
          src.find("MCFRAME_FAULT_WRAPPER(MemManage_Handler, 1)") != std::string::npos &&
          src.find("MCFRAME_FAULT_WRAPPER(BusFault_Handler, 2)") != std::string::npos &&
          src.find("MCFRAME_FAULT_WRAPPER(UsageFault_Handler, 3)") != std::string::npos);

    const char* const startups[] = {
        "/src/platforms/stm32f4/startup_stm32f4.s",
        "/src/platforms/stm32g4/startup_stm32g4.s",
    };
    for (const char* path : startups) {
        std::ifstream s(root + path);
        check(path, s.good());
        if (!s.good()) continue;
        const std::string text((std::istreambuf_iterator<char>(s)),
                               std::istreambuf_iterator<char>());
        check("startup содержит слабые алиасы Fault-обработчиков",
              text.find(".weak HardFault_Handler") != std::string::npos &&
              text.find(".weak MemManage_Handler") != std::string::npos &&
              text.find(".weak BusFault_Handler") != std::string::npos &&
              text.find(".weak UsageFault_Handler") != std::string::npos);
    }
}

void test_fault_frame_decode() {
    (void)std::puts("fault frame decode:");

    using embed::arch::armv7m::decode_exception_frame;

    // Базовый кадр: R0..xPSR; значения уникальны (раньше PC читался из frame[6]).
    uint32_t basic[8];
    for (uint32_t i = 0u; i < 8u; ++i) basic[i] = 0x1000u + i;
    const auto b = decode_exception_frame(basic, 0xFFFFFFF9u);
    check("базовый кадр: не расширен", !b.extended);
    check_eq<unsigned>("базовый кадр: 8 слов", b.words, 8u);
    check_eq<unsigned long long>("базовый кадр: PC = frame[6]", b.pc, 0x1006ull);
    check_eq<unsigned long long>("базовый кадр: LR = frame[5]", b.lr, 0x1005ull);
    check_eq<unsigned long long>("базовый кадр: R0 = frame[0]", b.r0, 0x1000ull);
    check_eq<unsigned long long>("базовый кадр: xPSR = frame[7]", b.psr, 0x1007ull);
    check("базовый кадр: SP — база кадра",
          b.sp == static_cast<uint32_t>(reinterpret_cast<uintptr_t>(basic)));

    // FPU-кадр: 18 слов (S0–S15, FPSCR, reserved), затем базовый.
    uint32_t fpu[26];
    for (uint32_t i = 0u; i < 26u; ++i) fpu[i] = 0x2000u + i;
    const auto f = decode_exception_frame(fpu, 0xFFFFFFEDu);
    check("FPU-кадр: расширен", f.extended);
    check_eq<unsigned>("FPU-кадр: 26 слов", f.words, 26u);
    check_eq<unsigned long long>("FPU-кадр: PC = frame[24]", f.pc, 0x2018ull);
    check_eq<unsigned long long>("FPU-кадр: LR = frame[23]", f.lr, 0x2017ull);
    check_eq<unsigned long long>("FPU-кадр: R0 = frame[18]", f.r0, 0x2012ull);
    check_eq<unsigned long long>("FPU-кадр: R12 = frame[22]", f.r12, 0x2016ull);
    check_eq<unsigned long long>("FPU-кадр: xPSR = frame[25]", f.psr, 0x2019ull);
    check_eq<unsigned long long>("FPU-кадр: старый PC-слот — не PC",
                                 f.pc, 0x2018ull);
    check("... и он отличается от frame[6]", f.pc != fpu[6]);

    // Стыковка с build_task_frame(): SP указывает на S0 (sp + 24).
    uint32_t stack[128];
    for (uint32_t& w : stack) w = 0xDEADBEEFu;
    static int marker = 0;
    void (*fn)(void*) = &body;
    uint32_t* sp = embed::arch::armv7m::build_task_frame(
        stack + (sizeof(stack) / sizeof(stack[0])), fn, &marker, true);
    check("build_task_frame вернул SP", sp != nullptr);
    if (sp != nullptr) {
        uint32_t* hw_frame = sp + 24u;   // R4–R11 (8) + S16–S31 (16)
        const auto d = decode_exception_frame(hw_frame, 0xFFFFFFEDu);
        check("FPU-раскладка: PC указывает на тело задачи",
              d.pc == static_cast<uint32_t>(reinterpret_cast<uintptr_t>(fn)));
        check("FPU-раскладка: LR указывает на task_exit_loop",
              d.lr == static_cast<uint32_t>(reinterpret_cast<uintptr_t>(
                  &embed::arch::armv7m::task_exit_loop)));
        check("FPU-раскладка: R0 — контекст задачи",
              d.r0 == static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&marker)));
        check_eq<unsigned long long>("FPU-раскладка: xPSR с Thumb-битом",
                                     d.psr, 0x01000000ull);
        check("FPU-раскладка: SP — начало аппаратного фрейма",
              d.sp == static_cast<uint32_t>(reinterpret_cast<uintptr_t>(hw_frame)));
    }
}

void test_wait_queue() {
    (void)std::puts("wait queue:");

    embed::wait_queue q;
    embed::task a, b, c;
    (void)a.init(&body, nullptr, "a", 32u, 5u);
    (void)b.init(&body, nullptr, "b", 32u, 1u);
    (void)c.init(&body, nullptr, "c", 32u, 1u);

    check("push(a)", q.push(&a));
    check("push(b)", q.push(&b));
    check("push(c)", q.push(&c));
    check_eq<unsigned>("размер очереди", static_cast<unsigned>(q.size()), 3u);

    // b и c одного приоритета: FIFO, поэтому b раньше c; a — последний.
    check("первым идёт высший приоритет", q.front() == &b);
    check_eq<unsigned long long>("pop -> b",
          static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(q.pop_highest())),
          static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&b)));
    check_eq<unsigned long long>("pop -> c",
          static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(q.pop_highest())),
          static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&c)));
    check_eq<unsigned long long>("pop -> a",
          static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(q.pop_highest())),
          static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&a)));
    check("очередь пуста", q.empty());

    check("повторный push(a)", q.push(&a));
    check("повторная постановка отклонена", !q.push(&a));
    check("remove(a)", q.remove(&a));
    check("remove(a) повторно — false", !q.remove(&a));
    check("очередь пуста после remove", q.empty());

    // resort() восстанавливает порядок при смене приоритета, сохраняя FIFO равных.
    check("повторный push(a) для resort", q.push(&a));
    check("push(b) для resort", q.push(&b));
    check("push(c) для resort", q.push(&c));
    a.priority_ = 0u;
    q.resort();
    check("resort: a поднялся в начало", q.front() == &a);
    check_eq<unsigned>("resort: размер не изменился",
                       static_cast<unsigned>(q.size()), 3u);
    a.priority_ = 9u;
    q.resort();
    check("resort: a опустился в конец", q.front() == &b);
    check_eq<unsigned long long>("resort: FIFO b -> c",
          static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(b.wait_next_)),
          static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&c)));
    while (!q.empty()) (void)q.pop_highest();
}

#if MCFRAME_TEST_HOOKS
struct AdvanceTickCtx {
    embed::scheduler* s = nullptr;
};

void advance_tick_hook(void* arg) noexcept {
    auto* c = static_cast<AdvanceTickCtx*>(arg);
    if (c != nullptr && c->s != nullptr) c->s->advance_ticks(1u);
}

struct ChainInnerCtx {
    embed::scheduler* s = nullptr;
    embed::task* mid = nullptr;
    embed::task* low = nullptr;
    uint32_t mid_priority = 0xFFFFFFFFu;
    uint32_t low_priority = 0xFFFFFFFFu;
};

void chain_inner_hook(void* arg) noexcept {
    auto* c = static_cast<ChainInnerCtx*>(arg);
    if (c == nullptr) return;
    if (c->mid != nullptr) c->mid_priority = c->mid->priority();
    if (c->low != nullptr) c->low_priority = c->low->priority();
    // Дедлайн high (1 тик) истекает, mid (100) и low (без таймаута) — нет.
    if (c->s != nullptr) c->s->advance_ticks(1u);
}

struct ChainOuterCtx {
    embed::scheduler* s = nullptr;
    embed::task* mid = nullptr;
    embed::task* low = nullptr;
    embed::task* high = nullptr;
    embed::mutex* m1 = nullptr;
    ChainInnerCtx inner{};
    embed::Status high_status = embed::Status::Fault;
    uint32_t after_mid = 0xFFFFFFFFu;
    uint32_t after_low = 0xFFFFFFFFu;
};

void chain_outer_hook(void* arg) noexcept {
    auto* c = static_cast<ChainOuterCtx*>(arg);
    if (c == nullptr || c->s == nullptr || c->high == nullptr) return;

    // mid уже спит на m2; high (prio 1) вытесняет всех.
    c->s->context_switch();

    c->inner.s = c->s;
    c->inner.mid = c->mid;
    c->inner.low = c->low;
    c->s->set_block_hook(&chain_inner_hook, &c->inner);
    c->high_status = c->m1->lock(1u);
    c->s->set_block_hook(nullptr, nullptr);

    c->after_mid = c->mid != nullptr ? c->mid->priority() : 0xFFFFFFFFu;
    c->after_low = c->low != nullptr ? c->low->priority() : 0xFFFFFFFFu;

    // Будим mid по его дедлайну (100 тиков), снимаем высокоприоритетный
    // high и возвращаем контекст mid, чтобы lock() завершил Timeout.
    c->s->advance_ticks(99u);
    (void)c->s->remove_task(c->high);
    c->s->context_switch();
}
#endif

void test_scheduler_objects() {
    (void)std::puts("scheduler objects:");

    using embed::Status;
    using embed::scheduler;
    using embed::task;

    check("memory init", embed::g_memory_manager.init(4096u, 512u) == Status::Ok);

    scheduler& s = scheduler::instance();
    check("scheduler init", s.init() == Status::Ok);

    static task low, high;
    static uint32_t low_stack[96];
    static uint32_t high_stack[96];

    check("low init", low.init(&body, nullptr, "low", 96u, 5u) == Status::Ok);
    check("add low", s.add_task(&low, low_stack, 96u));
    check("start", s.start() == Status::Ok);
    check("первая задача — low", s.current_task() == &low);

    // mcframe_fault_task_name() подставляет имя текущей задачи, если платформа не передала.
    embed::fault::clear();
    embed::fault::Info auto_task{};
    auto_task.kind = embed::fault::Kind::Panic;
    auto_task.pc   = 0x08000001u;
    embed::fault::capture(auto_task);
    const embed::fault::Record* at = embed::fault::last();
    check("имя задачи подставлено планировщиком",
          at != nullptr && at->task[0] == 'l' && at->task[1] == 'o');
    embed::fault::clear();

    check("high init", high.init(&body, nullptr, "high", 96u, 1u) == Status::Ok);
    check("add high", s.add_task(&high, high_stack, 96u));
    check("high ещё не вытеснил low (mock)",
          s.current_task() == &low);

    embed::mutex m;
    check("low захватил мьютекс", m.lock() == Status::Ok);
    check("владелец — low", m.owner() == &low);

    s.context_switch();
    check("high стал текущим", s.current_task() == &high);

    const Status st = m.lock(0u);
    check("high упёрся в занятый мьютекс",
          st == Status::Ok || st == Status::Fault);
    check("high стоит в очереди ожидания", m.waiters() == 1u);
    check_eq<unsigned long long>("владелец унаследовал приоритет high",
          low.priority(), high.priority());

    // Разблокировать мьютекс может только владелец.
    m.unlock();
    check("чужой unlock не освобождает мьютекс", m.locked());
    check("владелец остался low", m.owner() == &low);
    check_eq<unsigned long long>("приоритет low не восстановлен чужим unlock",
          low.priority(), high.priority());

    s.context_switch();
    check("low снова текущая для своего unlock", s.current_task() == &low);

    m.unlock();
    check_eq<unsigned long long>("после unlock приоритет low восстановлен",
          low.priority(), low.base_priority());
    check("мьютекс свободен", !m.locked());
    check("high разбужен", high.is_ready() || high.is_running());

    // Действующий приоритет меняется отдельно от назначенного.
    const uint32_t base = low.base_priority();
    check("set_effective_priority(1)", s.set_effective_priority(&low, 1u) == Status::Ok);
    check_eq<unsigned long long>("действующий приоритет 1", low.priority(), 1u);
    check_eq<unsigned long long>("назначенный приоритет не тронут",
          low.base_priority(), base);
    check("вернуть приоритет", s.set_effective_priority(&low, base) == Status::Ok);

    // Сторожевой маркер стека.
    check("стек low цел", s.stack_guard_ok(&low));
    low_stack[0] = 0u;
    check("затёртый маркер обнаружен", !s.stack_guard_ok(&low));
    low_stack[0] = embed::kStackGuardMagic;
    check("маркер восстановлен", s.stack_guard_ok(&low));

    // Таймаут: задача засыпает, тик выставляет timed_out; снимаем high, чтобы текущей стала low.
    (void)s.remove_task(&high);
    s.context_switch();
    check("low снова текущая", s.current_task() == &low);

    check("block_on(3) принят", s.block_on(nullptr, 3u) == Status::Ok);
    check("low спит", low.is_sleeping());
    s.advance_ticks(3u);
    check("после 3 тиков low проснулась", low.is_ready());
    check("... по таймауту, а не по событию", low.timed_out());

    s.context_switch();
    check("low снова running", low.is_running());

    // wake_pending: пробуждение до block_on не теряется.
    check("wakeup(running) -> pending", s.wakeup(&low) == Status::Ok);
    check("block_on видит pending и не засыпает",
          s.block_on(nullptr, 5u) == Status::Ok && low.is_running());
    check("... старый timed_out сброшен", !low.timed_out());

    // Смена приоритета ждущей задачи перестраивает очередь.
    embed::wait_queue wq;
    static task other;
    check("other init", other.init(&body, nullptr, "other", 96u, 1u) == Status::Ok);
    check("wq push(other)", wq.push(&other));
    check("wq push(low)", wq.push(&low));
    check("первым идёт other", wq.front() == &other);
    check("set_priority(low, 0)", s.set_priority(&low, 0u) == Status::Ok);
    check("после смены приоритета low в начале очереди", wq.front() == &low);
    check("set_priority(low, 5)", s.set_priority(&low, 5u) == Status::Ok);
    check("после понижения other снова первый", wq.front() == &other);
    while (!wq.empty()) (void)wq.pop_highest();

    // Тот же контракт для sleep()/sleep_for().
    check("wakeup(running) -> pending для sleep", s.wakeup(&low) == Status::Ok);
    check("sleep() видит pending и не засыпает",
          s.sleep() == Status::Ok && low.is_running());
    check("... wake_pending сброшен", !low.wake_pending());

    check("wakeup(running) -> pending для sleep_for", s.wakeup(&low) == Status::Ok);
    check("sleep_for() видит pending и не засыпает",
          s.sleep_for(5u) == Status::Ok && low.is_running());
    check("... wake_pending сброшен после sleep_for", !low.wake_pending());
    check("... задача не попала в sleep_list", s.sleep_count() == 0u);

    // Таймаут сна — обычное пробуждение, не Timeout block_on().
    check("sleep_for(2) усыпляет", s.sleep_for(2u) == Status::Ok && low.is_sleeping());
    s.advance_ticks(2u);
    check("после 2 тиков задача проснулась", low.is_ready());
    check("сон не выставил timed_out", !low.timed_out());
    s.context_switch();
    check("low снова running после сна", low.is_running());

    // Семафор: очередь ожидания и сигнал.
    embed::semaphore<embed::sem_type::binary> sem;
    sem.signal();
    check("семафор: wait забирает сигнал", sem.wait(0u) == Status::Ok);
    check("семафор: счётчик пуст", sem.value() == 0u);
}

void test_mutex_boost_rollback() {
#if MCFRAME_TEST_HOOKS
    (void)std::puts("mutex boost rollback:");

    using embed::Status;
    using embed::scheduler;
    using embed::task;

    scheduler& s = scheduler::instance();
    embed::TaskHandler owner = s.current_task();
    check("есть текущая задача-владелец", owner != nullptr);
    if (owner == nullptr) return;

    embed::mutex m;
    check("owner захватил мьютекс", m.lock() == Status::Ok);

    static task waiter;
    static uint32_t waiter_stack[96];
    check("waiter init", waiter.init(&body, nullptr, "waiter_t", 96u, 1u) == Status::Ok);
    check("add waiter", s.add_task(&waiter, waiter_stack, 96u));

    s.context_switch();
    check("waiter стал текущим", s.current_task() == &waiter);

    // Хук продвигает тик, пока waiter в очереди: дедлайн истекает, lock(1) -> Timeout.
    AdvanceTickCtx ctx{&s};
    s.set_block_hook(&advance_tick_hook, &ctx);
    const Status st = m.lock(1u);
    s.set_block_hook(nullptr, nullptr);

    check("lock(1) завершился по таймауту", st == Status::Timeout);
    check_eq<unsigned long long>("boost владельца откатан после Timeout",
          owner->priority(), owner->base_priority());
    check("мьютекс остался у владельца", m.locked() && m.owner() == owner);
    check_eq<unsigned>("очередь ожидания пуста", static_cast<unsigned>(m.waiters()), 0u);
    check("waiter разбужен по таймауту", waiter.is_ready());

    (void)s.remove_task(&waiter);
    s.context_switch();
    check("owner снова текущая", s.current_task() == owner);

    m.unlock();
    check("мьютекс освобождён владельцем", !m.locked());
#endif
}

void test_mutex_pi_chain() {
#if MCFRAME_TEST_HOOKS
    (void)std::puts("mutex priority inheritance chain:");

    using embed::Status;
    using embed::scheduler;
    using embed::task;

    scheduler& s = scheduler::instance();
    embed::TaskHandler low = s.current_task();
    check("есть текущая задача-владелец (low)", low != nullptr);
    if (low == nullptr) return;

    check("low base -> 6", s.set_priority(low, 6u) == Status::Ok);
    check("low base_priority == 6", low->base_priority() == 6u);

    embed::mutex m2;
    check("low захватил m2", m2.lock() == Status::Ok);
    // low держит m2 и спит без таймаута, чтобы не оказаться в ready-очереди.
    check("low усыплён без таймаута", s.sleep() == Status::Ok);

    static task mid, high;
    static uint32_t mid_stack[96];
    static uint32_t high_stack[96];

    check("mid init", mid.init(&body, nullptr, "mid_pi", 96u, 4u) == Status::Ok);
    check("add mid", s.add_task(&mid, mid_stack, 96u));
    s.context_switch();
    check("mid стал текущим", s.current_task() == &mid);

    embed::mutex m1;
    check("mid захватил m1", m1.lock() == Status::Ok);

    check("high init", high.init(&body, nullptr, "high_pi", 96u, 1u) == Status::Ok);
    check("add high", s.add_task(&high, high_stack, 96u));

    ChainOuterCtx ctx;
    ctx.s = &s;
    ctx.mid = &mid;
    ctx.low = low;
    ctx.high = &high;
    ctx.m1 = &m1;
    s.set_block_hook(&chain_outer_hook, &ctx);
    const Status st = m2.lock(100u);
    s.set_block_hook(nullptr, nullptr);

    check("lock(mid, 100) завершился по таймауту", st == Status::Timeout);
    check("high.lock(1) завершился по таймауту",
          ctx.high_status == Status::Timeout);
    check("boost дошёл до mid", ctx.inner.mid_priority == 1u);
    check("boost прошёл по цепочке до low (владельца m2)",
          ctx.inner.low_priority == 1u);
    check("после таймаута high mid откатан к base",
          ctx.after_mid == 4u);
    check("после таймаута high low откатан к 4",
          ctx.after_low == 4u);
    check("текущая задача — mid", s.current_task() == &mid);
    check("после снятия ожидающих low восстановлен к base 6",
          low->priority() == low->base_priority() && low->base_priority() == 6u);
    check("m2 остался у low", m2.locked() && m2.owner() == low);

    // Возвращаем low в ready, снимаем mid и отдаём контекст low.
    check("wakeup(low)", s.wakeup(low) == Status::Ok);
    check("remove mid", s.remove_task(&mid) == Status::Ok);
    s.context_switch();
    check("low снова текущий", s.current_task() == low);
    m2.unlock();
    check("m2 освобождён", !m2.locked());

    (void)s.set_priority(low, 5u);
#endif
}

}

int main() {
    (void)std::puts("=== MCFrame P0 tests (fault/wait) ===");
    test_fault_record();
    test_pendsv_exc_return();
    test_f4g4_fault_capture_wired();
    test_fault_frame_decode();
    test_wait_queue();
    test_scheduler_objects();
    test_mutex_boost_rollback();
    test_mutex_pi_chain();

    (void)std::printf("\n%d/%d проверок пройдено", g_total - g_failed, g_total);
    if (g_failed != 0) {
        (void)std::printf(", провалено: %d\n", g_failed);
        return 1;
    }
    (void)std::printf(" — все тесты пройдены\n");
    return 0;
}
