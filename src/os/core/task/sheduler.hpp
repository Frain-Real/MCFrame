#pragma once

#include "task.hpp"
#include "../../iplatform.hpp"
#include "../../config/os_config.hpp"
#include "../../config/time_config.hpp"
#include "../../time/duration.hpp"

namespace embed {

/// Планировщик (singleton): add_task() сам инициализирует стек, idle-задача
/// создаётся всегда, context_switch() — единственное место, меняющее state.
class scheduler {
public:
    static constexpr uint32_t kMaxCores    = config::kMaxCores;
    static constexpr uint32_t kMaxPriority = config::kMaxPriority;
    static constexpr uint32_t kIdleStackWords = 128;

    static scheduler& instance() noexcept {
        static scheduler s;
        return s;
    }

    /// Статический хук для TimerModule::RegisterSystemHook(): контекст не нужен.
    static void tick_hook(void*) noexcept { instance().tick(); }

    scheduler(const scheduler&)            = delete;
    scheduler& operator=(const scheduler&) = delete;

    /// Инициализация; ошибка, если менеджер памяти не готов (нет пула стеков).
    Status init() noexcept;

    bool started() const noexcept { return started_; }

    Status create_idle_task() noexcept;

    bool add_task(TaskHandler t, uint32_t* stack, Size stack_words,
                  uint32_t core_id = kAnyCore) noexcept;

    /// Удалить задачу; если удаляется ТЕКУЩАЯ — ядро тут же получает новую.
    /// Возврат: Ok | NotFound | InvalidArg | PermissionDenied (idle).
    Status remove_task(TaskHandler t) noexcept;

    Status start() noexcept;

    void yield() noexcept;

    Status sleep() noexcept;
    /// Сон в ТИКАХ планировщика (для прикладного кода — sleep_for_ms()).
    Status sleep_for(uint32_t ticks) noexcept;

    /// Сон в мс с округлением ВВЕРХ до тика (0 — yield).
    Status sleep_for_ms(uint32_t ms) noexcept {
        const uint32_t tick_ms = config::OsTimer::TickMs();
        return sleep_for(chrono::milliseconds(ms).ticks_ceil(tick_ms));
    }

    /// Длительность больше 2^32 мс разбивается на порции.
    Status sleep_for(chrono::Duration d) noexcept {
        uint64_t ms = d.ms_ceil();
        while (ms > 0xFFFFFFFFu) {
            const Status st = sleep_for_ms(0xFFFFFFFFu);
            if (st != Status::Ok) return st;
            ms -= 0xFFFFFFFFu;
        }
        return sleep_for_ms(static_cast<uint32_t>(ms));
    }

    /// Сон до дедлайна (мс); после пробуждения пересчитывает остаток.
    Status sleep_until_ms(uint64_t deadline_ms) noexcept {
        for (;;) {
            const uint64_t now = config::OsTimer::NowMs();
            if (deadline_ms <= now) return sleep_for(0u);
            const uint64_t left = deadline_ms - now;
            const Status st = sleep_for_ms(left > 0xFFFFFFFFu
                                           ? 0xFFFFFFFFu
                                           : static_cast<uint32_t>(left));
            if (st != Status::Ok) return st;
        }
    }

    Status sleep_until(chrono::TimePoint tp) noexcept {
        return sleep_until_ms(tp.ms());
    }

    chrono::TimePoint now() const noexcept {
        return chrono::TimePoint::from_ms(config::OsTimer::NowMs());
    }

    static uint32_t tick_ms() noexcept { return config::OsTimer::TickMs(); }

    Status wakeup(TaskHandler t, uint32_t core_id = kAnyCore) noexcept;

    /// Завершить ТЕКУЩУЮ задачу и отдать ядро; Ok | NotFound | PermissionDenied (idle).
    /// После возврата задача ещё исполняется до PendSV: стек освобождает ВНЕШНИЙ код.
    Status exit() noexcept;

    /// Тиков с запуска (монотонно); база абсолютных дедлайнов.
    uint64_t now_ticks() const noexcept
    {
        Lock lock;
        return tick_count_;
    }

    /// Заблокировать текущую задачу БЕЗ очереди ожидания (ticks==0 — без таймаута),
    /// будит адресно wakeup(); примитивам нужен block_on_locked().
    Status block_on(void* obj, uint32_t ticks = 0) noexcept;

    /// Заблокировать под Lock, проверив предикат: проверка и постановка в очередь —
    /// одна критическая секция, иначе пробуждение теряется. Lock переходит сюда.
    /// Возврат: Ok | Timeout | Fault | NotFound | AlreadyExists.
    Status block_on_locked(Lock& lock, wait_queue& q, void* obj,
                           uint32_t ticks = 0) noexcept;

    /// Разбудить самую приоритетную задачу из q; true, если кто-то был разбужен.
    bool unblock_one(wait_queue& q) noexcept;

    /// Разбудить ВСЕХ из q (EventFlags перепроверяют маску); число разбуженных.
    Size unblock_all(wait_queue& q) noexcept;

#if MCFRAME_TEST_HOOKS
    using BlockHook = void (*)(void*);
    /// Тестовый хук: вызывается в block_on_locked() ПОСЛЕ постановки в очередь и до unlock.
    void set_block_hook(BlockHook hook, void* ctx) noexcept {
        block_hook_ = hook;
        block_hook_ctx_ = ctx;
    }
#endif

    /// Совместимость: разбудить первую задачу, ждущую на obj (линейный поиск).
    bool unblock_one(void* obj) noexcept;

    /// Изменить приоритет (назначенный и действующий); переставляет в ready-очереди.
    Status set_priority(TaskHandler t, uint32_t priority) noexcept;

    /// Изменить ТОЛЬКО действующий приоритет (для PI/ceiling).
    Status set_effective_priority(TaskHandler t, uint32_t priority) noexcept;

    void tick() noexcept;

    /// Квант round-robin в тиках; 0 — выключить (строго приоритетное).
    void     set_time_slice(uint32_t ticks) noexcept { time_slice_ticks_ = ticks; }
    uint32_t time_slice() const noexcept { return time_slice_ticks_; }

    /// Сменить контекст: сохранить SP уходящей, выбрать следующую, загрузить контекст.
    void context_switch() noexcept;

    /// Середина переключения: сохранить SP уходящей, вернуть SP следующей (или
    /// saved_sp). Отдельно от context_switch(), т.к. PendSV должен быть сбалансирован
    /// по MSP; вызывать с запрещёнными прерываниями.
    uint32_t* prepare_context_switch(uint32_t* saved_sp) noexcept;

    /// Продвинуть задержки спящих сразу на ticks тиков (скачок времени после
    /// глубокого сна). Только из контекста задачи (idle), не из прерывания.
    void advance_ticks(uint32_t ticks) noexcept;

    /// Продвинуть время после глубокого сна по миллисекундам: целые тики
    /// применяются сразу, дробный остаток копится до следующего вызова.
    void advance_ms(uint32_t ms) noexcept;

    TaskHandler current_task() noexcept {
        const uint32_t core = platform::ops().current_core();
        return (core < core_count_) ? cores_[core].current : nullptr;
    }

    /// Исполняется ли idle этого ядра (дешёвый замер загрузки CPU, точность — тик).
    bool idle_running() const noexcept {
        const uint32_t core = platform::ops().current_core();
        if (core >= core_count_) return false;
        return cores_[core].current == &idle_tcb_;
    }

    /// Цела ли стража стека (kStackGuardMagic); проверяется в переключении для уходящей.
    bool stack_guard_ok(TaskHandler t) const noexcept;

    /// Тиков до ближайшей спящей задачи (kNoDeadline — таких нет).
    uint32_t next_sleep_ticks() const noexcept;
    Size     task_count()  const noexcept { return all_tasks_.size(); }

    /// Снимок указателей на задачи (включая idle) без удержания Lock при обходе.
    Size     task_snapshot(TaskHandler* out, Size max) noexcept;

    uint32_t core_count()  const noexcept { return core_count_; }
    uint32_t ready_count(uint32_t core_id) const noexcept {
        if (core_id >= core_count_) return 0u;
        return cores_[core_id].ready_count;
    }
    Size sleep_count() const noexcept { return sleep_list_.size(); }
    /// Локальный счётчик тиков ядра (round-robin); диагностика для тестов.
    uint32_t core_tick_count(uint32_t core_id) const noexcept {
        return (core_id < core_count_) ? cores_[core_id].tick_count : 0u;
    }
    uint64_t tick_count() const noexcept
    {
        Lock lock;
        return tick_count_;
    }

    /// Сколько раз просили переключение (диагностика для mock-сборки).
    Size switch_requests() const noexcept { return switch_requests_; }

    /// Статическое потребление RAM планировщиком.
    static constexpr Size static_bytes() noexcept { return sizeof(scheduler); }

private:
    scheduler() noexcept = default;

    struct core_state {
        TaskHandler          current = nullptr;
        task_queue_list    ready[kMaxPriority];
        uint32_t          ready_count = 0;
        uint32_t          ready_mask  = 0;   // бит p = ready[p] непуст
        uint32_t          core_id     = 0;
        uint32_t          tick_count  = 0;   // локальные тики для round-robin
    };

    core_state           cores_[kMaxCores]{};
    uint32_t             core_count_ = 0;

    task_queue_list      sleep_list_;
    task_registry        all_tasks_;

    task                 idle_tcb_{};
    uint32_t             idle_stack_[kIdleStackWords]{};

    bool                 started_    = false;
    bool                 initialized_ = false;
    uint64_t             tick_count_ = 0;
    uint32_t             advance_remainder_ms_ = 0u;  // дробный остаток deep sleep
    uint32_t             time_slice_ticks_ = config::kTimeSliceTicks;
#if MCFRAME_TEST_HOOKS
    BlockHook            block_hook_ = nullptr;
    void*                block_hook_ctx_ = nullptr;
#endif
    Size                 switch_requests_ = 0;   // диагностика (см. switch_requests)

    uint32_t find_least_loaded_core() const noexcept;
    TaskHandler pick_next(core_state& core) const noexcept;
    bool ready_push(core_state& core, TaskHandler t) noexcept;   // false, если уже в очереди
    void ready_remove(core_state& core, TaskHandler t) noexcept;
    Status set_priority_locked(TaskHandler t, uint32_t priority,
                               bool update_base) noexcept;
    void check_preempt(core_state& core) noexcept;
    /// ticks_step == 1 — обычный тик; больше — «догон» после скачка времени.
    void process_sleep_list(uint32_t ticks_step) noexcept;
    void switch_to(core_state& core, TaskHandler next) noexcept;
    /// Единственная точка запроса переключения (считает диагностику).
    void request_context_switch() noexcept;
};

}
