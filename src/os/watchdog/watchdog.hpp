#pragma once
// Сторожевой таймер: аппаратный сброс + посмертная диагностика в BKP.
// В STOP таймер считает, но кормить некому — sleep_limit_ms() сообщает power, сколько можно спать.

#include "../common.hpp"
#include "../iplatform.hpp"
#include "../config/time_config.hpp"
#include "../core/primitives/types.hpp"   // atomic_t: отметки пишут задачи, читает тик

namespace embed::watchdog {

/// Причина последнего сброса — словарь платформы.
using ResetCause = platform::ResetCause;

enum class Mode : uint8_t {
    Off     = 0u,   ///< без железа: слежение и диагностика на стенде
    Warning = 1u,   ///< предупреждение (колбэк + отметка), затем сброс
    Reset   = 2u    ///< перестаём кормить: сбрасывает железо
};

/// Индекс «участник неизвестен».
inline constexpr uint32_t kNoParticipant = 0xFFFFFFFFu;

#ifndef MCFRAME_WATCHDOG_SLOTS
#define MCFRAME_WATCHDOG_SLOTS 6u
#endif

/// Участник слежения; check_in() безопасна из задачи и прерывания.
class Participant {
public:
    Participant() noexcept = default;
    Participant(const Participant&)            = delete;
    Participant& operator=(const Participant&) = delete;

/// Зарегистрировать участника: имя, срок, мин. интервал (0 — не проверять).
    Status init(const char* name,
                uint32_t    timeout_ms,
                uint32_t    min_interval_ms = 0u) noexcept;

/// «Я жив» — в конце успешного цикла; Ok | NotFound | AlreadyExists (раньше
/// min_interval_ms — учтено как нарушение).
    Status check_in() noexcept;

/// Явный отказ: сервис перестаёт кормить железо, не дожидаясь срока.
    void fail() noexcept;

    const char* name() const noexcept { return name_; }
    uint32_t timeout_ms() const noexcept { return timeout_ms_; }
    uint32_t min_interval_ms() const noexcept { return min_interval_ms_; }
    uint32_t checks() const noexcept { return checks_.load(MemoryOrderRelaxed); }
    uint32_t misses() const noexcept { return misses_.load(MemoryOrderRelaxed); }
    bool     failed() const noexcept { return failed_.load(MemoryOrderSeqCst); }
    bool     registered() const noexcept { return used_; }

    /// Сколько мс прошло с последней отметки.
    uint32_t age_ms() const noexcept;

    static constexpr Size static_bytes() noexcept { return sizeof(Participant); }

private:
    friend class Service;

    const char* name_            = nullptr;
    uint32_t    timeout_ms_      = 0u;
    uint32_t    min_interval_ms_ = 0u;

/// Атомарно: пишут задачи/прерывания, читает тик.
    atomic_t<uint32_t> last_ms_{0u};
    atomic_t<uint32_t> checks_{0u};
    atomic_t<uint32_t> misses_{0u};

    /// Отказ: пишет задача, читает тик.
    atomic_bool failed_{false};

    bool used_ = false;
};

/// Снимок статистики сервиса.
struct Stats {
    uint32_t participants   = 0u;
    uint32_t checks         = 0u;
    uint32_t kicks          = 0u;
    uint32_t misses         = 0u;
    uint32_t early_checks   = 0u;
    uint32_t warnings       = 0u;
    uint32_t stalls         = 0u;
    uint32_t refused_stalls = 0u;
    uint32_t deep_sleeps    = 0u;
    uint32_t slept_ms       = 0u;
    uint32_t rearms         = 0u;
    uint32_t max_late_ms    = 0u;
    bool     hardware       = false;
};

/// Посмертная запись: что известно о причине ПРЕДЫДУЩЕЙ перезагрузки.
struct Fault {
    bool     valid        = false;
    uint32_t cause        = 0u;     ///< биты ResetCause
    uint32_t participant  = kNoParticipant;
    uint32_t late_ms      = 0u;
    uint32_t boot_count   = 0u;
};

struct Config {
    Mode     mode = Mode::Reset;

/// Период проверки и кормления, мс; он же задержка обнаружения просрочки.
    uint32_t check_period_ms = 100u;

/// Запас к max(сроки) для аппаратного таймаута; 0 — авто.
    uint32_t hw_margin_ms = 0u;

/// Время на пробуждение и обнаружение (плюс гранулярность платформы); 0 — авто.
    uint32_t sleep_safety_ms = 0u;

    /// Предел allow_stall; 0 — запрещены.
    uint32_t max_stall_ms = 0u;

    /// Первый резервный регистр для посмертной отметки (занимает 4 подряд).
    /// Нулевой регистр занят меткой часов (RTC), поэтому по умолчанию 1.
    uint8_t note_base = 1u;

    /// Mode::Warning: вызывается из прерывания тика — короткий колбэк без блокировок.
    Callback_h on_warning = nullptr;
    void*      warning_arg = nullptr;
};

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

/// Рассчитать таймаут и причину сброса (железо не запускает);
/// возврат: Ok | AlreadyExists | InvalidArg | NotSupported | NoMemory.
    Status init(const Config& cfg) noexcept;

    bool initialized() const noexcept { return inited_; }

    /// Запустить аппаратный таймер, когда система готова; идемпотентно.
    Status start() noexcept;

    /// Остановить: Ok | NotSupported (IWDG не умеет) | Unavailable.
    Status stop() noexcept;

    Mode mode() const noexcept { return cfg_.mode; }

    /// Аппаратный таймаут, который обеспечило железо.
    uint32_t hardware_timeout_ms() const noexcept { return hw_timeout_ms_; }

    /// Сколько можно не просыпаться (kNoDeadline — без ограничения).
    uint32_t sleep_limit_ms() noexcept;

    /// Разрешить длительную операцию: сервис кормит железо, не судя сроки;
    /// окно ограничено max_stall_ms. Возврат: Ok | NotSupported.
    Status allow_stall(uint32_t ms) noexcept;

    /// Сколько мс осталось от окна (0 — окна нет).
    uint32_t stall_left_ms() noexcept;

    Stats stats() noexcept;
    Fault last_fault() noexcept;
    Status clear_fault() noexcept;

    /// Снять защёлку просрочки и начать слежение заново: сбрасываются fail,
    /// сроки стартуют заново, таймер сразу кормится. Вызовы считаются (Stats::rearms).
    Status rearm() noexcept;

    /// Причина последнего сброса (прочитана один раз при init).
    uint32_t reset_cause() const noexcept { return reset_cause_; }

    static constexpr Size static_bytes() noexcept { return sizeof(Service); }

private:
    Service() noexcept = default;

    void on_tick() noexcept;
    void on_slept(uint32_t slept_ms) noexcept;
    Status register_participant(Participant& p) noexcept;
    void   count_early() noexcept;
    void   note_fault(uint32_t participant, uint32_t late_ms) noexcept;
    void   kick(uint32_t now) noexcept;
    /// Индексы относительные: Config::note_base прибавляется здесь.
    bool     note_write(uint16_t index, uint16_t value) noexcept;
    uint16_t note_read(uint16_t index) noexcept;
    static bool time_reached(uint32_t now, uint32_t deadline) noexcept {
        return static_cast<int32_t>(now - deadline) >= 0;
    }

    friend class Participant;

    Config   cfg_{};
    bool     inited_   = false;
    bool     running_  = false;
    bool     hardware_ = false;

    uint32_t hw_timeout_ms_   = 0u;
    uint32_t kick_period_ms_  = 0u;
    uint32_t sleep_safety_ms_ = 0u;

    Participant* slots_[MCFRAME_WATCHDOG_SLOTS]{};
    uint32_t     participants_ = 0u;

    uint32_t last_kick_ms_   = 0u;
    uint32_t stall_until_ms_ = 0u;   ///< 0 — окна нет

    bool     fault_noted_ = false;
    bool     warned_      = false;
    /// В прошлой загрузке сторож успел записать отметку (флаг в регистре-метке).
    bool     fault_prev_boot_ = false;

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

// Посмертная отметка: kNoteCount резервных регистров от Config::note_base.
// Признак прошлой просрочки хранится младшим битом регистра-метки, а не
// отдельным регистром: так отметка занимает 1..4 и не заходит на OTA (5..8).
constexpr uint16_t kNoteIdxMagic = 0u;   ///< признак «регистры наши»
constexpr uint16_t kNoteIdxBoot  = 1u;   ///< номер текущей загрузки
constexpr uint16_t kNoteIdxFault = 2u;   ///< индекс участника + 1 (0 — не было)
constexpr uint16_t kNoteIdxLate  = 3u;   ///< опоздание, мс (обрезано до 65535)
constexpr uint16_t kNoteCount    = 4u;

/// 'W','D' — признак, что резервные регистры принадлежат сторожу.
constexpr uint16_t kNoteMagic = 0x5744u;
/// Метка после записи посмертной отметки: младший бит — «просрочка была».
constexpr uint16_t kNoteMagicFault = 0x5745u;

} // namespace embed::watchdog
