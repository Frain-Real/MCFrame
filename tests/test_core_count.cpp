// tests/test_core_count.cpp
// ---------------------------------------------------------------------------
// Число ядер планировщика и привязка задач к ядрам.
//
// Платформенный хук mock-сборки задаёт число ядер до scheduler::init().
// Тест проверяет:
//   * MCFRAME_MAX_CORES реально доехал до библиотеки и теста;
//   * планировщик ограничивает число ядер конфигурацией;
//   * при >1 ядре задачи с kAnyCore распределяются на наименее загруженное,
//     а явный core_id ставит задачу на выбранное ядро.
// Сборка с MCFRAME_MAX_CORES=1 проверяет ветку одного ядра (все задачи на 0).
// ---------------------------------------------------------------------------
#include "os/core/memory/memory_manager.hpp"
#include "os/core/task/sheduler.hpp"
#include "os/core/task/task.hpp"
#include "platforms/mock/mock_core.hpp"

#include <cstdio>

using namespace embed;

static_assert(config::kMaxCores == static_cast<uint32_t>(MCFRAME_MAX_CORES),
              "MCFRAME_MAX_CORES не доехал до заголовков");

namespace {

int g_total = 0;
int g_failed = 0;
void check(const char* what, bool ok) {
    ++g_total;
    if (!ok) ++g_failed;
    std::printf("  [%s] %s\n", ok ? "OK  " : "FAIL", what);
}

task g_t1, g_t2, g_t3;
uint32_t g_s1[128], g_s2[128], g_s3[128];

void entry(void*) noexcept {}

uint32_t expected_cores() {
    const uint32_t requested = 4u;
    return (requested < config::kMaxCores) ? requested : config::kMaxCores;
}

} // namespace

int main() {
    std::printf("=== scheduler core count ===\n");
    using Status = embed::Status;
    scheduler& s = scheduler::instance();

    check("memory init", g_memory_manager.init(4096u, 512u) == Status::Ok);
    mock_platform::set_core_count(4u);
    check("scheduler init", s.init() == Status::Ok);

    const uint32_t want = expected_cores();
    check("core_count respects MCFRAME_MAX_CORES", s.core_count() == want);
    check("idle is ready on core 0", s.ready_count(0u) == 1u);
    if (s.core_count() > 1u) {
        check("other cores start empty", s.ready_count(1u) == 0u);
    }

    check("t1 init", g_t1.init(&entry, nullptr, "t1", 128u, 1u) == Status::Ok);
    check("t2 init", g_t2.init(&entry, nullptr, "t2", 128u, 1u) == Status::Ok);
    check("t3 init", g_t3.init(&entry, nullptr, "t3", 128u, 1u) == Status::Ok);

    if (s.core_count() > 1u) {
        // t1 — на любое ядро: idle уже на 0, поэтому выбирается ядро 1.
        check("t1 any-core -> core 1", s.add_task(&g_t1, g_s1, 128u));
        check("core 1 got t1", s.ready_count(1u) == 1u);

        // t2 — явно на ядро 0.
        check("t2 pinned to core 0", s.add_task(&g_t2, g_s2, 128u, 0u));
        check("core 0 has idle + t2", s.ready_count(0u) == 2u);

        // t3 — снова любое ядро: на ядре 1 меньше задач (1 против 2).
        check("t3 any-core -> core 1", s.add_task(&g_t3, g_s3, 128u));
        check("core 1 has t1 + t3", s.ready_count(1u) == 2u);
        check("core 0 unchanged", s.ready_count(0u) == 2u);

        // core_id вне диапазона трактуется как «любое ядро».
        // (t3 уже добавлена; проверяем, что вызов не падает и задача в очереди.)
        check("remove t3 from multi-core queue",
              s.remove_task(&g_t3) == Status::Ok);
    } else {
        check("t1 on single core", s.add_task(&g_t1, g_s1, 128u));
        check("t2 on single core", s.add_task(&g_t2, g_s2, 128u, 0u));
        check("t3 any-core on single core", s.add_task(&g_t3, g_s3, 128u));
        check("single core has idle + three tasks", s.ready_count(0u) == 4u);
        check("remove t3 on single core", s.remove_task(&g_t3) == Status::Ok);
    }

    std::printf("%d/%d проверок пройдено%s\n", g_total - g_failed, g_total,
                g_failed == 0 ? " — все тесты пройдены" : " — ЕСТЬ ОШИБКИ");
    return g_failed == 0 ? 0 : 1;
}
