#pragma once
// Сторожевой таймер: аппаратный сброс + посмертная диагностика.
// Модель участников: каждый отмечается check_in() в конце цикла работы, а сервис в тике
// проверяет сроки ВСЕХ участников и кормит железо, только если живы все.
// Опоздание -> прекращение кормления, сброс аппаратным таймером, причина пишется в BKP.
// Без WWDG: он тактируется от PCLK1 и останавливается в STOP; роль окна играет min_interval_ms.
// Длительные операции — только allow_stall(ms), ограниченный Config::max_stall_ms.
// В STOP таймер считает, но кормить некому — sleep_limit_ms() сообщает power, сколько можно спать.

#include "../common.hpp"
#include "../iplatform.hpp"
#include "../config/time_config.hpp"
#include "../core/primitives/types.hpp"   // atomic_t: отметки пишут задачи, читает тик

namespace embed::watchdog {

/// Причина последнего сброса — словарь платформы.
using ResetCause = platform::ResetCause;

/// Режим работы сервиса.
enum class Mode : uint8_t {
    Off     = 0u,   ///< железо не запускаем: слежение и диагностика на стенде
    Warning = 1u,   ///< при просрочке — предупреждение (колбэк + отметка), затем сброс
    Reset   = 2u    ///< при просрочке — перестаём кормить: сбрасывает железо
};

/// Индекс «участник неизвестен».
inline constexpr uint32_t kNoParticipant = 0xFFFFFFFFu;

/// Ёмкость таблицы участников (настраивается под приложение).
#ifndef MCFRAME_WATCHDOG_SLOTS
#define MCFRAME_WATCHDOG_SLOTS 6u
#endif

/// Участник слежения: «то, что обязано работать». Объект статический, принадлежит приложению.
/// check_in() безопасна из задачи и прерывания, поэтому last_ms_ атомарное.
class Participant {
public:
    Participant() noexcept = default;
    Participant(const Participant&)            = delete;
    Participant& operator=(const Participant&) = delete;

/// Зарегистрировать участника (сервис уже должен быть инициализирован): имя, срок, мин. интервал (0 — не проверять).
    Status init(const char* name,
                uint32_t    timeout_ms,
                uint32_t    min_interval_ms = 0u) noexcept;

/// «Я жив» — в конце успешного цикла, а НЕ в начале.
/// Возврат: Ok | NotFound | AlreadyExists (раньше min_interval_ms — учтено как нарушение).
    Status check_in() noexcept;

/// Явный отказ: сервис перестаёт кормить железо, не дожидаясь срока (например, отвал датчика).
    void fail() noexcept;

    const char* name() const noexcept { return name_; }
    uint32_t timeout_ms() const noexcept { return timeout_ms_; }
    uint32_t min_interval_ms() const noexcept { return min_interval_ms_; }
    uint32_t checks() const noexcept { return checks_.load(MemoryOrderRelaxed); }
    uint32_t misses() const noexcept { return misses_.load(MemoryOrderRelaxed); }
    bool     failed() const noexcept { return failed_.load(MemoryOrderSeqCst); }
    bool     registered() const noexcept { return used_; }

    /// Сколько миллисекунд прошло с последней отметки (для отчётов).
    uint32_t age_ms() const noexcept;

    static constexpr Size static_bytes() noexcept { return sizeof(Participant); }

private:
    friend class Service;

    const char* name_            = nullptr;
    uint32_t    timeout_ms_      = 0u;
    uint32_t    min_interval_ms_ = 0u;

/// Атомарно: пишет задача/прерывание, читает тик (обычная переменная нарушила бы правило проекта).
    atomic_t<uint32_t> last_ms_{0u};
    atomic_t<uint32_t> checks_{0u};
    atomic_t<uint32_t> misses_{0u};

    /// Отказ («я больше не работаю»): пишет задача, читает тик.
    atomic_bool failed_{false};

    bool used_ = false;
};

/// Снимок статистики сервиса.
struct Stats {
    uint32_t participants   = 0u;   ///< зарегистрировано участников
    uint32_t checks         = 0u;   ///< сколько раз проверяли сроки
    uint32_t kicks          = 0u;   ///< сколько раз покормили железо
    uint32_t misses         = 0u;   ///< сколько раз принято решение о просрочке
    uint32_t early_checks   = 0u;   ///< отметок раньше min_interval_ms
    uint32_t warnings       = 0u;   ///< предупреждений о просрочке
    uint32_t stalls         = 0u;   ///< разрешённых длительных операций
    uint32_t refused_stalls = 0u;   ///< отказов в длительной операции
    uint32_t deep_sleeps    = 0u;   ///< сколько раз система спала под сторожем
    uint32_t slept_ms       = 0u;   ///< суммарно проспано под сторожем, мс
    uint32_t rearms         = 0u;   ///< сколько раз снимали защёлку просрочки
    uint32_t max_late_ms    = 0u;   ///< максимальное опоздание отметки
    bool     hardware       = false;///< аппаратный таймер запущен
};

/// Посмертная запись: что известно о причине ПРЕДЫДУЩЕЙ перезагрузки.
struct Fault {
    bool     valid        = false;  ///< есть достоверная информация
    uint32_t cause        = 0u;     ///< биты ResetCause
    uint32_t participant  = kNoParticipant;
    uint32_t late_ms      = 0u;     ///< насколько участник опоздал
    uint32_t boot_count   = 0u;     ///< номер текущей загрузки
};

/// Настройка сервиса.
struct Config {
    Mode     mode = Mode::Reset;

/// Период проверки и кормления, мс; он же задержка обнаружения просрочки.
    uint32_t check_period_ms = 100u;

/// Запас к max(сроки): аппаратный таймаут = max + запас; 0 — авто (2 × check_period + запас на пробуждение).
    uint32_t hw_margin_ms = 0u;

/// Время на пробуждение и обнаружение (плюс гранулярность платформы), вычитается из бюджета сна; 0 — авто.
    uint32_t sleep_safety_ms = 0u;

    /// Предел одной длительной операции (allow_stall). 0 — запрещены.
    uint32_t max_stall_ms = 0u;

    /// Первый резервный регистр для посмертной отметки (занимает 4 подряд).
    uint8_t note_base = 0u;

/// Предупреждение до сброса (Mode::Warning); вызывается из прерывания тика — короткий колбэк без блокировок и сна.
    Callback_h on_warning = nullptr;
    void*      warning_arg = nullptr;
};

/// Сервис сторожевого таймера.
class Service {
public:
    static Service& instance() noexcept {
        static Service s;
        return s;
    }

    Service(const Service&)            = delete;
    Service& operator=(const Service&) = delete;

    /// Хук системного тика: OsTimer::RegisterSystemHook(&Service::tick_hook, nullptr).
    static void tick_hook(void*) noexcept { instance().on_tick(); }

    /// Источник ограничения сна для power::Supervisor (регистрируется в init).
    static uint32_t sleep_limit_hook(void* ctx) noexcept;
    static void     slept_hook(void* ctx, uint32_t slept_ms) noexcept;

/// Рассчитать таймаут, прочитать причину сброса и номер загрузки; железо НЕ запускает (это делает start()).
/// Возврат: Ok | AlreadyExists | InvalidArg | NotSupported | NoMemory (power не принял ограничение сна).
    Status init(const Config& cfg) noexcept;

    bool initialized() const noexcept { return inited_; }

/// Запустить аппаратный таймер, когда система готова; идемпотентно.
    Status start() noexcept;

/// Остановить: Ok | NotSupported (IWDG не умеет) | Unavailable.
    Status stop() noexcept;

    Mode mode() const noexcept { return cfg_.mode; }

    /// Аппаратный таймаут, который реально обеспечило железо.
    uint32_t hardware_timeout_ms() const noexcept { return hw_timeout_ms_; }

/// Сколько можно не просыпаться, чтобы сторож не сбросил (kNoDeadline — без ограничения).
    uint32_t sleep_limit_ms() noexcept;

/// Разрешить длительную операцию (стирание Flash, калибровка): сервис кормит железо, не судя сроки.
/// Окно ограничено max_stall_ms и истекает само. Возврат: Ok | NotSupported.
    Status allow_stall(uint32_t ms) noexcept;

    /// Сколько миллисекунд осталось от текущего окна (0 — окна нет).
    uint32_t stall_left_ms() noexcept;

    Stats stats() noexcept;
    Fault last_fault() noexcept;
    Status clear_fault() noexcept;

/// Снять защёлку просрочки и начать слежение заново (после самостоятельного восстановления подсистемы):
/// сбрасываются и признак fail, сроки стартуют заново, таймер сразу кормится. Вызовы считаются (Stats::rearms):
/// это единственный способ отменить решение о сбросе, поэтому N подмигиваний — диагноз.
    Status rearm() noexcept;

    /// Причина последнего сброса (прочитана один раз при init).
    uint32_t reset_cause() const noexcept { return reset_cause_; }

    static constexpr Size static_bytes() noexcept { return sizeof(Service); }

private:
    Service() noexcept = default;

    void on_tick() noexcept;
    /// Система спала slept_ms: пересчитать сроки и покормить таймер.
    void on_slept(uint32_t slept_ms) noexcept;
    /// Регистрация участника (вызывает Participant::init).
    Status register_participant(Participant& p) noexcept;
    /// Учесть отметку раньше min_interval_ms (вызывает Participant::check_in).
    void   count_early() noexcept;
    void   note_fault(uint32_t participant, uint32_t late_ms) noexcept;
    void   kick(uint32_t now) noexcept;
    /// Индексы — ОТНОСИТЕЛЬНЫЕ (kNoteIdx*): Config::note_base прибавляется
    /// здесь, чтобы вызывающий код не повторял это в каждом обращении.
    bool     note_write(uint16_t index, uint16_t value) noexcept;
    uint16_t note_read(uint16_t index) noexcept;
    static bool time_reached(uint32_t now, uint32_t deadline) noexcept {
        return static_cast<int32_t>(now - deadline) >= 0;
    }

    friend class Participant;

    Config   cfg_{};
    bool     inited_   = false;   ///< init() выполнен
    bool     running_  = false;   ///< start() выполнен: сроки считаются
    bool     hardware_ = false;   ///< аппаратный таймер запущен

    uint32_t hw_timeout_ms_   = 0u;
    uint32_t kick_period_ms_  = 0u;
    uint32_t sleep_safety_ms_ = 0u;

    Participant* slots_[MCFRAME_WATCHDOG_SLOTS]{};
    uint32_t     participants_ = 0u;

    uint32_t last_kick_ms_   = 0u;
    uint32_t stall_until_ms_ = 0u;   ///< 0 — окна длительной операции нет

    bool     fault_noted_ = false;   ///< посмертная отметка уже сделана
    bool     warned_      = false;   ///< решение о просрочке принято (защёлка)

    uint32_t checks_         = 0u;
    uint32_t kicks_          = 0u;
    uint32_t misses_         = 0u;
    uint32_t early_checks_   = 0u;
    uint32_t warnings_       = 0u;
    uint32_t stalls_         = 0u;
    uint32_t refused_stalls_ = 0u;
    uint32_t deep_sleeps_    = 0u;
    uint32_t slept_ms_       = 0u;
    uint32_t rearms_         = 0u;
    uint32_t max_late_ms_    = 0u;

    uint32_t reset_cause_ = 0u;
    uint32_t boot_count_  = 0u;
};

// Посмертная отметка: kNoteCount подряд идущих резервных регистров от Config::note_base;
// индексы — смещения внутри раскладки, магия проверяется отдельно kNoteMagic.
constexpr uint16_t kNoteIdxMagic = 0u;   ///< признак «регистры наши»
constexpr uint16_t kNoteIdxBoot  = 1u;   ///< номер текущей загрузки
constexpr uint16_t kNoteIdxFault = 2u;   ///< индекс участника + 1 (0 — не было)
constexpr uint16_t kNoteIdxLate  = 3u;   ///< опоздание, мс (обрезано до 65535)
constexpr uint16_t kNoteIdxFBoot = 4u;   ///< в какой загрузке была просрочка
constexpr uint16_t kNoteCount    = 5u;

/// 'W','D' — признак, что резервные регистры принадлежат сторожу.
constexpr uint16_t kNoteMagic = 0x5744u;

} // namespace embed::watchdog
