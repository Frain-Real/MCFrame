#pragma once
// Супервизор энергосбережения: статистика нагрузки и выбор Sleep/DeepSleep;
// частоту на ходу не меняет, профиль выбирается один раз.

#include "../common.hpp"
#include "../iplatform.hpp"
#include "../config/time_config.hpp"

namespace embed::power {

/// Профиль частоты — словарь платформы (см. platform::PowerProfile).
using Profile = platform::PowerProfile;

enum class Mode : uint8_t {
    Run       = 0u,
    Sleep     = 1u,
    DeepSleep = 2u
};

/// Настройка супервизора.
struct Config {
    /// Применяется в init(), пока системный тик не запущен.
    Profile  profile = Profile::Performance;

    /// По умолчанию выключен: нужен вооружённый источник пробуждения.
    bool     allow_deep_sleep = false;

    uint32_t window_ms = 1000u;

    /// Гранулярность пробуждения платформы добавляется к порогу, мс.
    uint32_t deep_sleep_min_ms = 8u;

    /// 0 — по гарантии платформы.
    uint32_t deep_sleep_max_ms = 0u;
};

/// Снимок статистики; читается под критической секцией через stats().
struct Stats {
    uint32_t windows            = 0u;
    uint32_t window_ms          = 0u;
    uint32_t busy_ms            = 0u;
    uint32_t idle_ms            = 0u;
    uint8_t  load_percent       = 0u;
    uint8_t  peak_load_percent  = 0u;
    uint8_t  avg_load_percent   = 0u;

    uint32_t sleep_entries      = 0u;
    uint32_t deep_sleep_entries = 0u;
    uint32_t deep_sleep_ms      = 0u;

    uint32_t refused_short      = 0u;
    uint32_t refused_keep_awake = 0u;
    uint32_t refused_no_source  = 0u;
    uint32_t deep_sleep_failed  = 0u;
};

/// Нагрузка после перехода с from_hz на to_hz; насыщение 1000 %, >100 — не успевает.
uint32_t project_load_percent(uint32_t load_percent,
                              uint32_t from_hz,
                              uint32_t to_hz) noexcept;

class Supervisor {
public:
    static Supervisor& instance() noexcept {
        static Supervisor s;
        return s;
    }

    Supervisor(const Supervisor&)            = delete;
    Supervisor& operator=(const Supervisor&) = delete;

    /// Регистрировать до хука планировщика, чтобы видеть исполнявшуюся задачу.
    static void tick_hook(void*) noexcept { instance().on_tick(); }

    /// Возврат: Ok | AlreadyExists | NotSupported (профиль) | Busy (тик уже идёт).
    Status init(const Config& cfg) noexcept;

    /// Сменить политику; статистика сохраняется, профиль — только до старта тика.
    Status configure(const Config& cfg) noexcept;

    bool initialized() const noexcept { return inited_; }

    /// Пока жив Lease, глубокий сон запрещён: в STOP периферия не работает.
    class Lease {
    public:
        Lease() noexcept = default;
        Lease(const Lease&)            = delete;
        Lease& operator=(const Lease&) = delete;

        Lease(Lease&& other) noexcept : held_(other.held_) { other.held_ = false; }
        Lease& operator=(Lease&& other) noexcept {
            if (this != &other) { release(); held_ = other.held_; other.held_ = false; }
            return *this;
        }

        ~Lease() noexcept { release(); }

        bool held() const noexcept { return held_; }

        /// Отпустить досрочно, идемпотентно.
        void release() noexcept;

    private:
        friend class Supervisor;
        explicit Lease(bool held) noexcept : held_(held) {}
        bool held_ = false;
    };

    Lease keep_awake() noexcept;

    /// «Разбуди не позже чем через ms» (0 — снять подсказку).
    void set_wake_hint_ms(uint32_t ms) noexcept;

    /// Источник срока, невидимого ядру (например, сторож, считающий в STOP).
    struct SleepLimit {
        /// kNoDeadline — без ограничения.
        uint32_t (*limit_ms)(void* ctx) noexcept;
        /// Вызывается из контекста задачи, не из прерывания.
        void (*on_slept)(void* ctx, uint32_t slept_ms) noexcept;
    };

    static constexpr unsigned kMaxSleepLimits = 2u;

    /// Работает до init(): таблица читается в простое и init() её не очищает.
    Status add_sleep_limit(const SleepLimit& limit, void* ctx) noexcept;

    /// kNoDeadline — ограничение задаст платформа.
    uint32_t horizon_ms() noexcept;

    /// Контекст прерывания: учёт нагрузки и закрытие окон.
    void on_tick() noexcept;

    /// Контекст idle-задачи: выбрать режим и уснуть.
    void on_idle() noexcept;

    Stats    stats() noexcept;
    Mode     last_mode() const noexcept { return last_mode_; }
    Profile  profile() const noexcept { return profile_; }
    uint32_t sysclk_hz() const noexcept { return sysclk_hz_; }
    /// Сколько раз удерживали от глубокого сна.
    uint32_t keep_awake_count() const noexcept { return keep_awake_; }

    static constexpr Size static_bytes() noexcept { return sizeof(Supervisor); }

private:
    Supervisor() noexcept = default;

    struct Plan {
        Mode     mode  = Mode::Run;
        uint32_t sleep_ms = 0u;
    };

    Plan plan_idle() noexcept;
    Status apply_config(const Config& cfg) noexcept;
    void notify_slept(uint32_t slept_ms) noexcept;
    uint32_t horizon_locked() const noexcept;
    void close_window_locked() noexcept;
    void account_deep_sleep(uint32_t slept_ms) noexcept;

    Config   cfg_{};
    bool     inited_   = false;
    Profile  profile_  = Profile::Performance;
    uint32_t sysclk_hz_ = 0u;

    uint32_t window_ms_      = 0u;
    uint32_t window_busy_ms_ = 0u;
    uint32_t window_idle_ms_ = 0u;

    uint32_t windows_        = 0u;
    uint64_t load_sum_       = 0u;   // сумма процентов закрытых окон
    uint8_t  last_load_      = 0u;
    uint8_t  peak_load_      = 0u;

    uint32_t sleep_entries_      = 0u;
    uint32_t deep_entries_       = 0u;
    uint32_t deep_ms_            = 0u;
    uint32_t refused_short_      = 0u;
    uint32_t refused_keep_awake_ = 0u;
    uint32_t refused_no_source_  = 0u;
    uint32_t deep_failed_        = 0u;
    Mode     last_mode_          = Mode::Run;

    uint32_t keep_awake_  = 0u;
    uint32_t wake_hint_ms_ = 0u;   // 0 — подсказки нет

    const SleepLimit* limit_[kMaxSleepLimits]{};
    void*             limit_ctx_[kMaxSleepLimits]{};
    uint32_t          limit_count_ = 0u;
};

} // namespace embed::power
