// Межъядерные проверки на mock: IPI и удаление текущей задачи другого ядра.
// SMP статически запрещён (MCFRAME_MAX_CORES == 1), поэтому в обычной сборке
// тест проверяет только сам факт запрета и завершается без SMP-прогона.
#include "os/core/memory/memory_manager.hpp"
#include "os/core/task/sheduler.hpp"
#include "os/iplatform.hpp"
#include "platforms/mock/platform_core_mock.hpp"

#include <cstdio>

static_assert(embed::config::kMaxCores == 1u,
              "SMP запрещён: MCFRAME_MAX_CORES должен быть равен 1");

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
    (void)std::printf("  [%s] %-46s got=%lld expected=%lld\n",
                      ok ? "OK  " : "FAIL", what,
                      static_cast<long long>(got),
                      static_cast<long long>(expected));
}

void body(void*) noexcept {}

void test_ipi_contract() {
    (void)std::puts("platform IPI:");

    embed::mock_platform::set_core_count(2u);
    const embed::platform::Ops& ops = embed::platform::ops();
    check("mock сообщает 2 ядра",
          ops.core_count != nullptr && ops.core_count() == 2u);
    check("send_ipi заполнен", ops.send_ipi != nullptr);
    check("validate() проходит для 2 ядер", embed::platform::validate());

    embed::mock_platform::reset_ipi_counters();
    check("IPI ядру 1 доставлен", ops.send_ipi(1u));
    check_eq<unsigned long long>("счётчик IPI ядра 1",
                                 embed::mock_platform::ipi_count(1u), 1u);
    check_eq<unsigned long long>("счётчик IPI ядра 0 не тронут",
                                 embed::mock_platform::ipi_count(0u), 0u);
    check("IPI несуществующему ядру отклонён", !ops.send_ipi(2u));
    check_eq<unsigned long long>("... и не посчитан",
                                 embed::mock_platform::ipi_count(2u), 0u);
    embed::mock_platform::reset_ipi_counters();
}

void test_remove_task_other_core() {
    (void)std::puts("remove_task on another core:");

    using embed::Status;
    using embed::scheduler;
    using embed::task;

    embed::mock_platform::set_core_count(2u);
    check("memory init",
          embed::g_memory_manager.init(4096u, 512u) == Status::Ok);

    scheduler& s = scheduler::instance();
    check("scheduler init", s.init() == Status::Ok);
    check_eq<unsigned long long>("планировщик видит 2 ядра", s.core_count(), 2u);

    static task victim, fallback, queued;
    static uint32_t victim_stack[96];
    static uint32_t fallback_stack[96];
    static uint32_t queued_stack[96];
    check("victim init",
          victim.init(&body, nullptr, "victim", 96u, 3u) == Status::Ok);
    check("fallback init",
          fallback.init(&body, nullptr, "fallback", 96u, 5u) == Status::Ok);
    check("queued init",
          queued.init(&body, nullptr, "queued", 96u, 6u) == Status::Ok);

    embed::mock_platform::set_current_core(0u);
    check("start", s.start() == Status::Ok);
    check("ядро 0: idle", s.idle_running());

    check("add victim на ядро 1", s.add_task(&victim, victim_stack, 96u, 1u));
    check("add fallback на ядро 1",
          s.add_task(&fallback, fallback_stack, 96u, 1u));

    // Имитируем выбор задачи ядром 1: context_switch() обновляет учёт current/ready.
    embed::mock_platform::set_current_core(1u);
    s.context_switch();
    check("ядро 1: victim стала текущей", s.current_task() == &victim);
    check_eq<unsigned long long>("ready ядра 1: только fallback",
                                 s.ready_count(1u), 1u);

    embed::mock_platform::set_current_core(0u);
    embed::mock_platform::reset_ipi_counters();
    const embed::Size switches_before = s.switch_requests();

    check("remove victim с ядра 0", s.remove_task(&victim) == Status::Ok);
    check_eq<unsigned long long>("IPI ядру 1 отправлен",
                                 embed::mock_platform::ipi_count(1u), 1u);
    check_eq<unsigned long long>("ядру 0 IPI не нужен",
                                 embed::mock_platform::ipi_count(0u), 0u);
    check_eq<unsigned long long>("ядро 0 не просило переключение",
                                 s.switch_requests(), switches_before);
    check("ядро 0 по-прежнему на idle", s.idle_running());
    check_eq<unsigned long long>("victim удалена из реестра",
                                 s.task_count(), 1u);

    // Ядро 1 получило IPI: current обнулён, но контекст ещё исполняется — нужна смена.
    embed::mock_platform::set_current_core(1u);
    check("ядро 1: current удалён", s.current_task() == nullptr);
    const embed::Size before_ipi = s.switch_requests();
    s.tick();
    check("тик при current == nullptr просит переключение",
          s.switch_requests() > before_ipi);
    s.context_switch();
    check("ядро 1 перешло на fallback", s.current_task() == &fallback);
    check("fallback стала running", fallback.is_running());

    // Снятие НЕтекущей задачи с чужого ядра не требует IPI.
    embed::mock_platform::set_current_core(0u);
    check("add queued на ядро 1", s.add_task(&queued, queued_stack, 96u, 1u));
    embed::mock_platform::reset_ipi_counters();
    check("remove queued с ядра 0", s.remove_task(&queued) == Status::Ok);
    check_eq<unsigned long long>("IPI не отправлен",
                                 embed::mock_platform::ipi_count(1u), 0u);
    check_eq<unsigned long long>("осталась одна задача",
                                 s.task_count(), 1u);
}

void test_remote_wakeup_preempts() {
    (void)std::puts("wakeup on another core:");

    using embed::Status;
    using embed::scheduler;
    using embed::task;

    // Продолжаем сессию previous test: ядро 0 на idle, ядро 1 на fallback.
    scheduler& s = scheduler::instance();
    static task high;
    static uint32_t high_stack[96];
    check("high init",
          high.init(&body, nullptr, "high", 96u, 1u, embed::task_type::static_task, 1u) == Status::Ok);
    check("add high на ядро 1", s.add_task(&high, high_stack, 96u, 1u));

    embed::mock_platform::set_current_core(1u);
    s.context_switch();
    check("ядро 1: high стала текущей", s.current_task() == &high);
    check("sleep high", s.sleep_for(4u) == Status::Ok);
    check("high спит", high.is_sleeping());
    s.context_switch();
    check("ядро 1: high спит, работает fallback", s.current_task() != nullptr);

    embed::mock_platform::set_current_core(0u);
    embed::mock_platform::reset_ipi_counters();
    const embed::Size switches_before = s.switch_requests();
    check("wakeup high с ядра 0", s.wakeup(&high, 1u) == Status::Ok);
    check_eq<unsigned long long>("IPI целевому ядру 1",
                                 embed::mock_platform::ipi_count(1u), 1u);
    check_eq<unsigned long long>("ядро 0 не слало локальный запрос",
                                 s.switch_requests(), switches_before);
    check("high снова готова", high.is_ready());

    // Уборка: high снята с очереди ядра 1, fallback остаётся текущей.
    check("remove high", s.remove_task(&high) == Status::Ok);
    check_eq<unsigned long long>("осталась одна задача", s.task_count(), 1u);
}

void test_secondary_core_tick() {
    (void)std::puts("tick на вторичном ядре:");

    using embed::Status;
    using embed::scheduler;
    using embed::task;

    scheduler& s = scheduler::instance();
    static task sleeper;
    static uint32_t sleeper_stack[96];
    check("sleeper init",
          sleeper.init(&body, nullptr, "sleeper", 96u, 2u,
                       embed::task_type::static_task, 1u) == Status::Ok);
    check("add sleeper на ядро 1", s.add_task(&sleeper, sleeper_stack, 96u, 1u));

    // Ядро 1 работает на sleeper (приоритет выше fallback), затем sleeper спит.
    embed::mock_platform::set_current_core(1u);
    s.context_switch();
    check("ядро 1: sleeper текущая", s.current_task() == &sleeper);
    check("sleep sleeper", s.sleep_for(2u) == Status::Ok);
    check("sleeper спит", sleeper.is_sleeping());
    check_eq<unsigned long long>("один спящий", s.sleep_count(), 1u);

    // Тик вторичного ядра не двигает глобальные часы и не будит спящих.
    embed::mock_platform::set_current_core(1u);
    const uint64_t ticks_before = s.tick_count();
    s.tick();
    check_eq<unsigned long long>("тик ядра 1 не меняет tick_count",
                                 s.tick_count(), ticks_before);
    check_eq<unsigned long long>("тик ядра 1 не двигает sleep_list",
                                 s.sleep_count(), 1u);
    check("sleeper всё ещё спит", sleeper.is_sleeping());

    // Два тика ядра 0 — ровно две единицы времени и пробуждение.
    embed::mock_platform::set_current_core(0u);
    s.tick();
    check_eq<unsigned long long>("тик ядра 0 двигает tick_count",
                                 s.tick_count(), ticks_before + 1u);
    check("после одного тика ядра 0 sleeper ещё спит",
          sleeper.is_sleeping());
    s.tick();
    check_eq<unsigned long long>("второй тик ядра 0",
                                 s.tick_count(), ticks_before + 2u);
    check_eq<unsigned long long>("sleep_list опустел", s.sleep_count(), 0u);
    check("sleeper разбужен", sleeper.is_ready());

    // Уборка: ядро 1 переключается на sleeper и снимает его.
    embed::mock_platform::set_current_core(1u);
    s.context_switch();
    check("ядро 1: sleeper выбран", s.current_task() == &sleeper);
    check("remove sleeper", s.remove_task(&sleeper) == Status::Ok);
    s.context_switch();
    check_eq<unsigned long long>("осталась одна задача", s.task_count(), 1u);
}

}

int main() {
    (void)std::puts("=== MCFrame SMP tests ===");
    // SMP-контракт требует хотя бы двух ядер, но SMP запрещён статически:
    // MCFRAME_MAX_CORES > 1 не компилируется (см. os_config.hpp и CMake).
    if (embed::config::kMaxCores < 2u) {
        (void)std::printf("MCFRAME_MAX_CORES=%u: SMP запрещён, проверки пропущены\n",
                          static_cast<unsigned>(embed::config::kMaxCores));
        return 0;
    }
    test_ipi_contract();
    test_remove_task_other_core();
    test_remote_wakeup_preempts();
    test_secondary_core_tick();

    (void)std::printf("\n%d/%d проверок пройдено", g_total - g_failed, g_total);
    if (g_failed != 0) {
        (void)std::printf(", провалено: %d\n", g_failed);
        return 1;
    }
    (void)std::printf(" — все тесты пройдены\n");
    return 0;
}
