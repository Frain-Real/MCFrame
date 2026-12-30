// Сторожевой таймер STM32 на ПК: IWDG, расчёт таймаута, BKP и причина сброса.
// Сторож существует, чтобы уметь не работать: проверяются решения, а не вызовы.
// Модель считает, сколько раз таймер сработал бы, и хранит BKP-регистры.
#include "stm32_regs_fake.hpp"

#include "watchdog_stm32.hpp"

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
    (void)std::printf("  [%s] %-52s got=%lld expected=%lld\n",
                      ok ? "OK  " : "FAIL", what,
                      static_cast<long long>(got),
                      static_cast<long long>(expected));
}

using namespace embed;
using embed::test::g_bkp;
using embed::test::g_iwdg;
using embed::test::g_pwr;
using embed::test::g_rcc;

namespace wd = embed::stm32::watchdog;

// LSI 30–60 кГц, типовое 40 кГц.
constexpr uint32_t kLsiMin = 30000u;
constexpr uint32_t kLsiTyp = 40000u;
constexpr uint32_t kLsiMax = 60000u;

void resetHardware() {
    test::fakeReset();
}

void test_timeout_math() {
    (void)std::puts("расчёт таймаута по разбросу LSI:");
    resetHardware();

    check_eq<unsigned long long>("нулевой запрос -> 0", wd::closest_timeout_ms(0u), 0ull);

    // Обещанный срок — гарантированный минимум на всех частотах LSI.
    const uint32_t requests[] = {1u, 10u, 100u, 500u, 1000u, 2333u, 5000u, 10000u, 17400u};
    bool all_ok = true;
    bool all_reachable = true;
    for (uint32_t r : requests) {
        const uint32_t got = wd::closest_timeout_ms(r);
        if (got == 0u) all_reachable = false;
        else if (got < r) all_ok = false;
    }
    check("любой достижимый таймаут не меньше запрошенного", all_ok);
    check("до ~17 с любой срок достижим", all_reachable);

    // Больше предела независимого таймера — честный отказ.
    check_eq<unsigned long long>("слишком длинный срок -> 0 (не умеет)",
          wd::closest_timeout_ms(60000u), 0ull);

    // Дискретность: 1000 мс точно, 1010 — с округлением вверх.
    check_eq<unsigned long long>("1000 мс выражается точно",
          wd::closest_timeout_ms(1000u), 1000ull);
    check("1010 мс округляется вверх", wd::closest_timeout_ms(1010u) >= 1010u);
}

void test_start_sequence() {
    (void)std::puts("последовательность настройки IWDG:");
    resetHardware();

    const uint32_t requested = 6000u;
    const uint32_t timeout = wd::closest_timeout_ms(requested);
    check("срок достижим", timeout > 0u);

    check("start() == true", wd::start(timeout));
    check("таймер запущен (ключ 0xCCCC)", g_iwdg.started());
    check("запись PR/RLR разрешена (ключ 0x5555)", g_iwdg.write_access());
    check("счётчик перезагружен (ключ 0xAAAA)", g_iwdg.reload_keys() >= 1u);

    // PVU/RVU обязаны быть дожданы: модель показывает их на первом чтении SR.
    check("ожидание снятия PVU/RVU выполнено", g_iwdg.sr_polls() >= 2u);

    // При 60 кГц (худший случай) настроенный таймаут не меньше запрошенного.
    const uint32_t worst_case = g_iwdg.timeout_ms_at(kLsiMax);
    check("при 60 кГц таймаут не меньше запрошенного", worst_case >= requested);
    // На меньших частотах — больше: сброс позже, но никогда раньше.
    check("при 40 кГц таймаут длиннее (сброс не раньше срока)",
          g_iwdg.timeout_ms_at(kLsiTyp) >= worst_case);
    check("при 30 кГц таймаут ещё длиннее",
          g_iwdg.timeout_ms_at(kLsiMin) >= g_iwdg.timeout_ms_at(kLsiTyp));

    check("LSI включён", g_rcc.lsi_enabled());
    check("резервная область открыта для записи (DBP)",
          (g_pwr.cr() & PWR_CR_DBP) != 0u);

    const uint32_t reloads = g_iwdg.reload_keys();
    wd::kick();
    check_eq<unsigned long long>("kick() перезагружает счётчик",
          g_iwdg.reload_keys(), reloads + 1ull);
    check_eq<unsigned long long>("кормления посчитаны", wd::kicks(), reloads + 1ull);

    check("повторный start() не перезапускает таймер", wd::start(timeout));
    check("таймер по-прежнему работает", wd::running());
    check("остановка невозможна (IWDG не выключается)", !wd::stop());
    check("в возможностях нет Stoppable",
          (wd::caps() & static_cast<uint32_t>(platform::WatchdogCaps::Stoppable)) == 0u);
    check("заявлены Hardware/ResetCause/BackupNote",
          (wd::caps() & static_cast<uint32_t>(platform::WatchdogCaps::Hardware)) != 0u &&
          (wd::caps() & static_cast<uint32_t>(platform::WatchdogCaps::ResetCause)) != 0u &&
          (wd::caps() & static_cast<uint32_t>(platform::WatchdogCaps::BackupNote)) != 0u);
}

void test_write_protection_is_real() {
    (void)std::puts("защита записи PR/RLR (проверка самой модели):");
    resetHardware();

    // Без ключа 0x5555 запись PR/RLR теряется — как на железе.
    IWDG->PR  = 6u;
    IWDG->RLR = 4095u;
    check_eq<unsigned long long>("без ключа прескалер не записан", g_iwdg.prescaler(), 0ull);
    check_eq<unsigned long long>("без ключа перезагрузка не записана", g_iwdg.reload(), 0ull);

    IWDG->KR = 0x5555u;
    IWDG->PR  = 4u;
    IWDG->RLR = 1000u;
    check_eq<unsigned long long>("с ключом прескалер записан", g_iwdg.prescaler(), 4ull);
    check_eq<unsigned long long>("с ключом перезагрузка записана", g_iwdg.reload(), 1000ull);
}

void test_backup_notes() {
    (void)std::puts("посмертная отметка в резервных регистрах:");
    resetHardware();

    check_eq<unsigned long long>("до записи регистр пуст", wd::note_read(2u), 0ull);
    check("запись выполнена", wd::note_write(2u, 0x1234u));
    check_eq<unsigned long long>("значение читается", wd::note_read(2u), 0x1234ull);
    check("DBP выставлен автоматически", (g_pwr.cr() & PWR_CR_DBP) != 0u);

    // Индекс вне доступных регистров — отказ.
    check("индекс за границей -> false", !wd::note_write(wd::kNoteRegs, 1u));
    check_eq<unsigned long long>("чтение за границей -> 0", wd::note_read(99u), 0ull);

    // Отметка переживает сброс: модель сохраняет BKP при сбросе периферии.
    test::fakeResetKeepBackup();
    check_eq<unsigned long long>("отметка пережила сброс", wd::note_read(2u), 0x1234ull);
    check("причина последнего сброса — включение питания",
          (wd::read_reset_cause() &
           static_cast<uint32_t>(platform::ResetCause::PowerOn)) != 0u);

    // Платформа обязана записать отметку сразу после сброса, когда доступ к резервной области ещё закрыт.
    check("запись сразу после сброса", wd::note_write(3u, 0xBEEFu));
    check_eq<unsigned long long>("и она читается", wd::note_read(3u), 0xBEEFull);
}

void test_reset_cause() {
    (void)std::puts("причина последнего сброса:");
    resetHardware();

    g_rcc.regs.CSR = RCC_CSR_IWDGRSTF | RCC_CSR_PORRSTF;

    const uint32_t cause = wd::read_reset_cause();
    check("сброс от сторожа распознан",
          (cause & static_cast<uint32_t>(platform::ResetCause::IndependentWatchdog)) != 0u);
    check("включение питания распознано",
          (cause & static_cast<uint32_t>(platform::ResetCause::PowerOn)) != 0u);
    check("другие источники не приписаны",
          (cause & static_cast<uint32_t>(platform::ResetCause::Software)) == 0u);
    check("бит RMVF не хранится в CSR", (g_rcc.regs.CSR & RCC_CSR_RMVF) == 0u);

    // Чтение RCC_CSR снимает флаги: причина читается ровно один раз.
    check_eq<unsigned long long>("повторное чтение не находит причин",
          static_cast<unsigned long long>(wd::read_reset_cause()), 0ull);

    // Программный сброс распознаётся отдельно.
    g_rcc.regs.CSR = RCC_CSR_SFTRSTF;
    check("программный сброс распознан",
          (wd::read_reset_cause() &
           static_cast<uint32_t>(platform::ResetCause::Software)) != 0u);
}

}

int main() {
    (void)std::puts("=== сторожевой таймер STM32 на модели регистров ===");

    test_timeout_math();
    test_write_protection_is_real();
    test_start_sequence();
    test_backup_notes();
    test_reset_cause();

    (void)std::printf("\nвсего проверок: %d, провалено: %d\n", g_total, g_failed);
    if (g_failed != 0) (void)std::puts("FAIL");
    return (g_failed == 0) ? 0 : 1;
}
