// Сервис сторожа: участники, кормление, глубокий сон и посмертная диагностика.
// Сторож должен уметь не работать: проверяются решения — кто опоздал и когда кормление прекратилось.
// Модель не перезагружает хост: считает срабатывания и хранит BKP-регистры.
#include "os/watchdog/watchdog.hpp"
#include "os/power/power.hpp"
#include "os/shell/shell.hpp"
#include "os/shell/shell_diag.hpp"

#include "os/config/time_config.hpp"
#include "os/core/memory/memory_manager.hpp"
#include "os/core/task/sheduler.hpp"

#include "platform_watchdog_mock.hpp"
#include "platform_power_mock.hpp"

#include <cstdio>
#include <cstring>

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
    (void)std::printf("  [%s] %-54s got=%lld expected=%lld\n",
                      ok ? "OK  " : "FAIL", what,
                      static_cast<long long>(got),
                      static_cast<long long>(expected));
}

using embed::Status;
using embed::scheduler;
using embed::config::OsTimer;
using embed::watchdog::Service;
using embed::watchdog::Participant;
using embed::watchdog::Config;
using embed::watchdog::Mode;
using embed::watchdog::Stats;
using embed::watchdog::Fault;
namespace mock = embed::mock_platform;

Service&    W() { return Service::instance(); }
Stats    wstats() { return Service::instance().stats(); }

// Три подсистемы с разными сроками; аппаратный таймаут один — по самому долгому.
Participant g_sensor;
Participant g_link;
Participant g_slow;

constexpr uint32_t kSensorTimeout = 500u;
constexpr uint32_t kLinkTimeout   = 1000u;
constexpr uint32_t kSlowTimeout   = 5000u;
constexpr uint32_t kCheckPeriod   = 100u;
constexpr uint32_t kSleepSafety   = kCheckPeriod + 1000u;   // период + гранулярность RTC
constexpr uint16_t kNoteBase      = Config{}.note_base;
static_assert(kNoteBase == 1u, "watchdog notes must not start at RTC magic (BKP0)");
static_assert(kNoteBase + embed::watchdog::kNoteCount <= 5u,
              "watchdog notes must not overlap OTA notes (base 5)");

/// Прогон времени: тик ОС + продвижение модели «железа» на тот же шаг.
void run_ms(uint32_t ms, bool check_all = true, bool check_sensor = true,
            bool check_link = true, bool check_slow = true) {
    for (uint32_t i = 0; i < ms; ++i) {
        if (check_all && (i % 400u) == 0u) {
            if (check_sensor) (void)g_sensor.check_in();
            if (check_link)   (void)g_link.check_in();
            if (check_slow)   (void)g_slow.check_in();
        }
        OsTimer::TickIsr();
        mock::watchdog_model().advance(1u);
    }
}

void test_init() {
    (void)std::puts("инициализация и посмертная диагностика:");

    mock::WatchdogModel& m = mock::watchdog_model();
    m.reset();

    // Прошлая загрузка: сторож сбросил устройство, отметку успели записать.
    m.notes[0] = 0x4D43u;                                // метка RTC в BKP0
    m.notes[kNoteBase + embed::watchdog::kNoteIdxMagic] = embed::watchdog::kNoteMagicFault;
    m.notes[kNoteBase + embed::watchdog::kNoteIdxBoot]  = 7u;
    m.notes[kNoteBase + embed::watchdog::kNoteIdxFault] = 2u;   // участник с индексом 1
    m.notes[kNoteBase + embed::watchdog::kNoteIdxLate]  = 250u; // опоздал на 250 мс
    m.notes[5] = 0x1234u;                                // соседний регистр OTA

    m.reset_cause_flags = static_cast<uint32_t>(embed::platform::ResetCause::IndependentWatchdog);

    Config cfg{};
    cfg.check_period_ms = kCheckPeriod;

    // «Reset без железа» обязан быть ошибкой, а не тихой работой вхолостую.
    const uint32_t saved_caps = m.caps;
    m.caps = static_cast<uint32_t>(embed::platform::WatchdogCaps::ResetCause);
    check("Mode::Reset без аппаратного таймера -> NotSupported",
          W().init(cfg) == Status::NotSupported);
    check("после отказа сервис не инициализирован", !W().initialized());
    m.caps = saved_caps;

    Config zero{};
    zero.check_period_ms = 0u;
    check("check_period_ms == 0 -> InvalidArg", W().init(zero) == Status::InvalidArg);

    check("init() == Ok", W().init(cfg) == Status::Ok);
    check("повторный init() -> AlreadyExists", W().init(cfg) == Status::AlreadyExists);

    // Причина сброса прочитана ровно один раз: чтение RCC_CSR сбрасывает флаги.
    check_eq<unsigned long long>("причина сброса прочитана один раз", m.cause_reads, 1ull);
    check_eq<unsigned long long>("флаги причины сброса сняты чтением",
          m.reset_cause_flags, 0ull);
    check("причина = независимый сторожевой таймер",
          (W().reset_cause() &
           static_cast<uint32_t>(embed::platform::ResetCause::IndependentWatchdog)) != 0u);
    check_eq<unsigned long long>("метка RTC в BKP0 не затёрта",
          m.notes[0], 0x4D43ull);
    check_eq<unsigned long long>("регистр-метка сторожа переехал на base 1",
          m.notes[kNoteBase + embed::watchdog::kNoteIdxMagic],
          static_cast<unsigned long long>(embed::watchdog::kNoteMagic));
    check_eq<unsigned long long>("регистр OTA не затёрт",
          m.notes[5], 0x1234ull);

    const Fault f = W().last_fault();
    check("посмертная отметка распознана", f.valid);
    check_eq<unsigned long long>("участник из отметки", f.participant, 1ull);
    check_eq<unsigned long long>("опоздание из отметки", f.late_ms, 250ull);
    check_eq<unsigned long long>("счётчик загрузок увеличен", f.boot_count, 8ull);

    // Флаг прошлой просрочки считается один раз при init: подмена регистров
    // из работающей загрузки не превращает старую отметку в свежую.
    m.notes[kNoteBase + embed::watchdog::kNoteIdxMagic] = embed::watchdog::kNoteMagic;
    m.notes[kNoteBase + embed::watchdog::kNoteIdxFault] = 2u;
    check("флаг берётся из состояния на момент init", W().last_fault().participant == 1u);
    m.notes[kNoteBase + embed::watchdog::kNoteIdxMagic] = embed::watchdog::kNoteMagicFault;

    check("clear_fault() == Ok", W().clear_fault() == Status::Ok);
    check_eq<unsigned long long>("отметка стёрта в регистрах",
          m.notes[kNoteBase + embed::watchdog::kNoteIdxFault], 0ull);
    check_eq<unsigned long long>("регистр-метка снова без флага",
          m.notes[kNoteBase + embed::watchdog::kNoteIdxMagic],
          static_cast<unsigned long long>(embed::watchdog::kNoteMagic));
    check_eq<unsigned long long>("метка RTC пережила clear_fault",
          m.notes[0], 0x4D43ull);
    check("после clear_fault() участник неизвестен",
          W().last_fault().participant == embed::watchdog::kNoParticipant);

    // Сброс от сторожа без отметки обязан быть виден.
    m.reset_cause_flags = static_cast<uint32_t>(embed::platform::ResetCause::IndependentWatchdog);
    const Fault f2 = W().last_fault();
    check("сброс от сторожа без отметки распознан", f2.valid);
    check_eq<unsigned long long>("участник неизвестен", f2.participant,
          static_cast<unsigned long long>(embed::watchdog::kNoParticipant));
}

void test_participants_and_start() {
    (void)std::puts("участники и запуск:");

    mock::WatchdogModel& m = mock::watchdog_model();

    check("участник без имени -> InvalidArg",
          g_sensor.init(nullptr, kSensorTimeout) == Status::InvalidArg);
    check("срок 0 -> InvalidArg",
          g_sensor.init("sensor", 0u) == Status::InvalidArg);
    check("min_interval >= срока -> InvalidArg",
          g_sensor.init("sensor", 100u, 100u) == Status::InvalidArg);

    check("датчик зарегистрирован",
          g_sensor.init("sensor", kSensorTimeout, 300u) == Status::Ok);
    check("повторная регистрация -> AlreadyExists",
          g_sensor.init("sensor", kSensorTimeout) == Status::AlreadyExists);
    check("канал связи зарегистрирован",
          g_link.init("link", kLinkTimeout) == Status::Ok);
    check("медленная задача зарегистрирована",
          g_slow.init("slow", kSlowTimeout) == Status::Ok);

    // Отметка незарегистрированного участника — ошибка.
    Participant stray;
    check("отметка незарегистрированного -> NotFound", stray.check_in() == Status::NotFound);

    check_eq<unsigned long long>("сервис видит трёх участников",
          wstats().participants, 3ull);

    check("start() == Ok", W().start() == Status::Ok);
    check("start() дважды -> AlreadyExists", W().start() == Status::AlreadyExists);
    check("аппаратный таймер запущен", m.started);
    check_eq<unsigned long long>("первое кормление сразу при старте", m.kick_calls, 1ull);

    // Аппаратный таймаут = максимальный срок + период проверки + гранулярность сна.
    const uint32_t min_margin = 2u * kCheckPeriod + kSleepSafety;
    const uint32_t expected_hw = ((kSlowTimeout + min_margin + m.timeout_step_ms - 1u)
                                 / m.timeout_step_ms) * m.timeout_step_ms;
    check_eq<unsigned long long>("аппаратный таймаут с запасом", m.timeout_ms, expected_hw);
    check_eq<unsigned long long>("сервис сообщает фактический таймаут",
          W().hardware_timeout_ms(), m.timeout_ms);

    Participant late_task;
    check("регистрация после start() -> Busy",
          late_task.init("late", 100u) == Status::Busy);

    check("остановка независимого таймера невозможна (IWDG)",
          W().stop() == Status::NotSupported);
}

void test_kick_cadence() {
    (void)std::puts("кормление по расписанию:");

    mock::WatchdogModel& m = mock::watchdog_model();
    const uint32_t kicks0 = m.kick_calls;

    run_ms(kCheckPeriod - 1u);
    check_eq<unsigned long long>("до периода кормления нет",
          m.kick_calls - kicks0, 0ull);

    run_ms(1u);
    check_eq<unsigned long long>("на периоде — кормление", m.kick_calls - kicks0, 1ull);

    // 1000 мс: 10 кормлений, ни одной просрочки.
    const uint32_t kicks1 = m.kick_calls;
    run_ms(1000u);
    check_eq<unsigned long long>("за 1000 мс — 10 кормлений",
          m.kick_calls - kicks1, 10ull);
    check_eq<unsigned long long>("просрочек нет", wstats().misses, 0ull);
    check_eq<unsigned long long>("железо не срабатывало", m.expired, 0ull);

    check("отметки участников учтены", g_sensor.checks() > 0u);
    check_eq<unsigned long long>("участник не пропустил отметок", g_sensor.misses(), 0ull);
}

void test_deep_sleep_cooperation() {
    (void)std::puts("согласование с глубоким сном:");

    mock::WatchdogModel& m = mock::watchdog_model();
    mock::PowerModel& pm = mock::power_model();

    // Ограничение сна: аппаратный таймаут минус запас на пробуждение.
    const uint32_t limit = W().sleep_limit_ms();
    check_eq<unsigned long long>("сон ограничен сроком сторожа", limit,
          m.timeout_ms - kSleepSafety);

    // Супервизор обязан увидеть ограничение, иначе уснёт дольше срока сторожа.
    const uint32_t horizon = embed::power::Supervisor::instance().horizon_ms();
    check("горизонт сна супервизора не больше ограничения сторожа", horizon <= limit);
    check_eq<unsigned long long>("горизонт равен ограничению сторожа", horizon, limit);

    // Платформа обещает 4 с; сторож разрешает меньше — спим ровно разрешённое.
    pm.deep_horizon_ms = 4000u;
    const uint32_t kicks_before = m.kick_calls;
    const uint32_t slept_before = wstats().slept_ms;

    embed::power::Supervisor::instance().on_idle();

    const Stats s = wstats();
    check_eq<unsigned long long>("сон под сторожем засчитан", s.deep_sleeps, 1ull);
    check("сон длился не меньше запрошенного", s.slept_ms - slept_before > 0u);
    check("после сна сторож получил кормление", m.kick_calls > kicks_before);

    // Сроки после сна начинаются заново: во сне отметиться было некому.
    check_eq<unsigned long long>("датчик не «опоздал» из-за сна", g_sensor.misses(), 0ull);
    check_eq<unsigned long long>("просрочек нет", s.misses, 0ull);
    check("возраст отметки отсчитан от пробуждения", g_sensor.age_ms() < kSensorTimeout);

    // Железо: за время сна таймер не сработал.
    mock::watchdog_model().advance(s.slept_ms - slept_before);
    check_eq<unsigned long long>("за время сна сторож не сработал", m.expired, 0ull);

    const uint32_t kicks2 = m.kick_calls;
    run_ms(500u);
    check("после сна кормление продолжается", m.kick_calls > kicks2);
    check_eq<unsigned long long>("и просрочек по-прежнему нет", wstats().misses, 0ull);
}

void test_early_checks_and_stalls() {
    (void)std::puts("ранняя отметка и длительные операции:");

    mock::WatchdogModel& m = mock::watchdog_model();
    const Stats before = wstats();

    // Отметка раньше min_interval_ms — «крутится, но не работает»: программная замена WWDG.
    (void)g_sensor.check_in();
    const uint32_t early_before = wstats().early_checks;
    run_ms(350u,false);

    check("отметка в срок", g_sensor.check_in() == Status::Ok);
    check("ранняя отметка не нарушение",
          wstats().early_checks == early_before);
    check("слишком ранняя отметка распознана",
          g_sensor.check_in() == Status::AlreadyExists);
    check_eq<unsigned long long>("нарушение посчитано ровно одно",
          wstats().early_checks - early_before, 1ull);
    check("но просрочкой это не стало", wstats().misses == before.misses);

    // Длительная операция: окно ограничено конфигурацией (max_stall_ms = 0).
    check("длительные операции запрещены без предела в конфигурации",
          W().allow_stall(1000u) == Status::NotSupported);
    check_eq<unsigned long long>("отказ посчитан",
          wstats().refused_stalls - before.refused_stalls, 1ull);

    check("окно 0 мс отклонено", W().allow_stall(0u) == Status::NotSupported);

    // Пока окна нет, сон разрешён.
    check("сон не запрещён вне окна", W().sleep_limit_ms() > 0u);
    check_eq<unsigned long long>("остаток окна нулевой", W().stall_left_ms(), 0ull);

    check("кормление не прекращалось", m.kick_calls > 0u);
}

void test_miss_by_timeout() {
    (void)std::puts("просрочка по сроку:");

    mock::WatchdogModel& m = mock::watchdog_model();
    const Stats before = wstats();

    // Датчик перестаёт отмечаться; кормления идут, пока просрочка не обнаружена.
    run_ms(kSensorTimeout + 3u * kCheckPeriod,true,false);

    const Stats s = wstats();
    check("просрочка обнаружена", s.misses > before.misses);
    check("участник знает о своих пропусках", g_sensor.misses() > 0u);
    check("предупреждение выдано один раз", s.warnings - before.warnings == 1u);

    // Посмертная отметка: кто и насколько опоздал.
    check_eq<unsigned long long>("в отметке — индекс провинившегося",
          m.notes[kNoteBase + embed::watchdog::kNoteIdxFault], 1ull);  // sensor = индекс 0 → +1
    check("в отметке есть опоздание",
          m.notes[kNoteBase + embed::watchdog::kNoteIdxLate] > 0u);
    check_eq<unsigned long long>("отметка помечена флагом в регистре-метке",
          m.notes[kNoteBase + embed::watchdog::kNoteIdxMagic],
          static_cast<unsigned long long>(embed::watchdog::kNoteMagicFault));

    // Главное: кормление прекратилось — дальше железо сбросит устройство.
    const uint32_t kicks_at_miss = m.kick_calls;
    run_ms(m.timeout_ms + kCheckPeriod);
    check_eq<unsigned long long>("после просрочки железо не кормили ни разу",
          m.kick_calls, kicks_at_miss);
    check_eq<unsigned long long>("таймер сработал (устройство перезагрузилось)",
          m.expired, 1ull);

    // Защёлка: оживший участник не отменяет решение.
    const uint32_t kicks_after_reset = m.kick_calls;
    m.started = true;          // «железо» снова считает после сброса
    g_sensor.check_in();
    run_ms(3u * kCheckPeriod);
    check_eq<unsigned long long>("оживший участник не отменяет решение",
          m.kick_calls, kicks_after_reset);

    // Осознанное снятие защёлки: сервис снова кормит и считает сроки заново.
    check("rearm() == Ok", W().rearm() == Status::Ok);
    check_eq<unsigned long long>("снятие защёлки посчитано", wstats().rearms, 1ull);
    const uint32_t kicks_rearmed = m.kick_calls;
    run_ms(2u * kCheckPeriod);
    check("после rearm() кормление возобновилось", m.kick_calls > kicks_rearmed);
    check_eq<unsigned long long>("rearm() без защёлки -> AlreadyExists",
          static_cast<unsigned long long>(W().rearm()),
          static_cast<unsigned long long>(Status::AlreadyExists));
}

void test_miss_by_fail() {
    (void)std::puts("явный отказ участника:");

    mock::WatchdogModel& m = mock::watchdog_model();
    const Stats before = wstats();

    // Задача сообщает о неустранимой ошибке, не дожидаясь срока.
    g_link.fail();
    run_ms(kCheckPeriod + 1u,true);
    const uint32_t kicked = m.kick_calls;

    check("отказ участника обнаружен", wstats().misses > before.misses);
    check_eq<unsigned long long>("в отметке — отказавший участник",
          m.notes[kNoteBase + embed::watchdog::kNoteIdxFault], 2ull);  // link = индекс 1 → +1
    check_eq<unsigned long long>("отказавший участник назван", g_link.failed(), 1ull);

    run_ms(m.timeout_ms + kCheckPeriod);
    check_eq<unsigned long long>("после отказа кормления не было",
          m.kick_calls, kicked);
    check_eq<unsigned long long>("таймер сработал", m.expired, 2ull);

    // Приложение перезапустило подсистему: защёлка снимается вместе с признаком отказа.
    check("rearm() после отказа участника == Ok", W().rearm() == Status::Ok);
    check("признак отказа снят", !g_link.failed());
    const uint32_t kicks_rearmed = m.kick_calls;
    run_ms(2u * kCheckPeriod);
    check("после rearm() кормление возобновилось", m.kick_calls > kicks_rearmed);
    check_eq<unsigned long long>("снятий защёлки — два", wstats().rearms, 2ull);
}

void test_summary() {
    (void)std::puts("итоговая статистика:");

    const Stats s = wstats();
    check_eq<unsigned long long>("участников зарегистрировано", s.participants, 3ull);
    check_eq<unsigned long long>("аппаратный таймер — да", s.hardware ? 1ull : 0ull, 1ull);
    check("проверок сроков было много", s.checks > 0u);
    check("кормлений было много", s.kicks > 0u);
    check("максимальное опоздание зафиксировано", s.max_late_ms > 0u);
    check("снятий защёлки — два", s.rearms == 2u);
    check("статическое потребление RAM > 0", Service::static_bytes() > 0u);
    check("участник тоже занимает RAM", Participant::static_bytes() > 0u);
}

struct ShellOut {
    char buf[2048]{};
    embed::Size len = 0u;
};

void shell_out(void* ctx, const char* text) noexcept {
    auto* o = static_cast<ShellOut*>(ctx);
    const embed::Size n = std::strlen(text);
    if (o->len + n >= sizeof(o->buf)) return;
    for (embed::Size i = 0u; i < n; ++i) o->buf[o->len + i] = text[i];
    o->len += n;
    o->buf[o->len] = '\0';
}

void test_shell_power_diag() {
    (void)std::puts("power: последняя причина сброса:");

    ShellOut out;
    embed::shell::Console sh;
    sh.init(&shell_out, &out);
    embed::shell::add_diagnostics_commands(sh);
    sh.execute("power");
    check("power: супервизор инициализирован",
          std::strstr(out.buf, "power: initialized=yes") != nullptr);
    check("power: причина сброса из сторожа",
          std::strstr(out.buf, "last wake reason=independent watchdog") != nullptr);
    check("power: RTC backend показан",
          std::strstr(out.buf, "power: rtc backend=") != nullptr);
}

} // namespace

int main() {
    using namespace embed;

    (void)std::puts("=== тесты сторожевого таймера ===");

    if (g_memory_manager.init(4096u, 512u) != Status::Ok) {
        (void)std::puts("FAIL: memory init");
        return 1;
    }

    OsTimer::Config tcfg{};
    tcfg.min_tick_ms     = 1;
    tcfg.max_tick_ms     = 1000;
    tcfg.default_tick_ms = 1;
    if (OsTimer::Init(tcfg) != Status::Ok) {
        (void)std::puts("FAIL: timer init");
        return 1;
    }

    // Супервизор энергосбережения нужен для проверки ограничения сна.
    power::Config pcfg{};
    pcfg.allow_deep_sleep = true;
    pcfg.window_ms        = 1000u;
    if (power::Supervisor::instance().init(pcfg) != Status::Ok) {
        (void)std::puts("FAIL: power supervisor init");
        return 1;
    }

    // Хуки: супервизор первым (смотрит момент прерывания), затем сторож, затем планировщик.
    if (OsTimer::RegisterSystemHook(&power::Supervisor::tick_hook, nullptr) != Status::Ok ||
        OsTimer::RegisterSystemHook(&Service::tick_hook, nullptr) != Status::Ok ||
        OsTimer::RegisterSystemHook(&scheduler::tick_hook, nullptr) != Status::Ok) {
        (void)std::puts("FAIL: hook registration");
        return 1;
    }
    if (OsTimer::Start() != Status::Ok) {
        (void)std::puts("FAIL: timer start");
        return 1;
    }

    test_init();
    test_participants_and_start();
    test_kick_cadence();
    test_deep_sleep_cooperation();
    test_early_checks_and_stalls();
    test_miss_by_timeout();
    test_miss_by_fail();
    test_summary();
    test_shell_power_diag();

    (void)std::printf("\nвсего проверок: %d, провалено: %d\n", g_total, g_failed);
    if (g_failed != 0) (void)std::puts("FAIL");
    return (g_failed == 0) ? 0 : 1;
}
