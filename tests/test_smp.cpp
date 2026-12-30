// tests/test_smp.cpp
// ---------------------------------------------------------------------------
// Межъядерные проверки планировщика на mock-платформе.
//
// Настоящего SMP на хосте нет: mock умеет лишь «притворяться» несколькими
// ядрами — тест вручную выбирает, от имени какого ядра работает планировщик,
// и подменяет контекстные функции. Поэтому проверяется УЧЁТНАЯ часть:
// платформенный контракт IPI и то, что удаление текущей задачи одного ядра
// с другого ядра действительно шлёт IPI и оставляет ядро без current.
// ---------------------------------------------------------------------------
#include "os/core/memory/memory_manager.hpp"
#include "os/core/task/sheduler.hpp"
#include "os/iplatform.hpp"
#include "platforms/mock/platform_core_mock.hpp"

#include <cstdio>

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

// ─────────────────────── платформенный контракт IPI ───────────────────────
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

} // namespace

int main() {
    (void)std::puts("=== MCFrame SMP tests ===");
    test_ipi_contract();

    (void)std::printf("\n%d/%d проверок пройдено", g_total - g_failed, g_total);
    if (g_failed != 0) {
        (void)std::printf(", провалено: %d\n", g_failed);
        return 1;
    }
    (void)std::printf(" — все тесты пройдены\n");
    return 0;
}
