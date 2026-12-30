#pragma once
#include "../primitives/intrusive_list.hpp"
#include "../../common.hpp"
#include "../../config/os_config.hpp"

namespace embed {
    enum class task_type : uint8_t {
        static_task,
        dynamic_task
    };

    enum class task_state : uint8_t {
        idle,
        ready,
        running,
        suspended,  // вытеснена: готова, стоит в ready-очереди
        sleeping,
        blocked,
        done
    };

    class task;
    class wait_queue;
    class mutex;
    using TaskHandler = task*;

    namespace pi {
        /// Уведомить PI-связи о смене назначенного приоритета задачи (mutex.hpp).
        void task_priority_changed(TaskHandler t) noexcept;
    }

    static constexpr uint32_t kAnyCore = 0xFFFFFFFFu;

    /// Максимум задач; не меньше MCFRAME_MAX_TASKS (учёт менеджера памяти).
    static constexpr uint32_t kMaxTasks = 32;

    /// Задача; list_node<task> — первый базовый класс (узел очередей ready/sleep).
    class task : public list_node<task> {
    public:
        uint32_t*   sp_          = nullptr;
        task_func   fn_          = nullptr;
        const char* name_        = nullptr;
        uint32_t    priority_    = 0;         // 0 = высший
        uint32_t    stack_words_ = 0;         // в словах

        task_type   type_        = task_type::static_task;
        task_state  state_       = task_state::idle;
        void*       ctx_         = nullptr;

        uint32_t    delay_ticks_ = 0;
        uint32_t    core_        = kAnyCore;  // привязка к ядру (affinity)
        void*       wait_obj_    = nullptr;

        // Узел отдельный от list_node<task>: задача с таймаутом стоит и в очереди
        // ожидания объекта, и в sleep_list_ планировщика.
        TaskHandler wait_next_ = nullptr;
        TaskHandler wait_prev_ = nullptr;
        wait_queue* wait_queue_ = nullptr;
        Size        wait_depth_ = 0;

        // timed_out_ — проснулась ИМЕННО по таймауту; deadline_armed_ отличает
        // block_on(t != 0) от sleep_for(t).
        bool        timed_out_      = false;
        bool        deadline_armed_ = false;
        // Закрывает гонку «разбудили до входа в ожидание»: пробуждение не теряется.
        bool        wake_pending_   = false;

        // priority_ — действующий; base_priority_ — назначенный приложением.
        uint32_t    base_priority_ = 0;

        // PI-связи (обслуживает mutex): мьютекс, на котором задача ждёт, и
        // цепочка удерживаемых мьютексов через mutex::pi_next_.
        mutex*      pi_wait_mutex_ = nullptr;
        mutex*      pi_held_head_  = nullptr;

        // Дно стека хранит kStackGuardMagic (см. platform_stack_paint).
        uint32_t*   stack_base_ = nullptr;

        uint64_t    runtime_ticks_ = 0;
        uint32_t    switches_      = 0;

        task() noexcept = default;
        task(const task&)            = delete;
        task& operator=(const task&) = delete;

        /// Настройка задачи; повторный вызов для активной задачи запрещён.
        Status init(task_func entry, void* ctx, const char* name,
                    uint32_t stack_words, uint32_t priority = 0,
                    task_type type = task_type::static_task,
                    uint32_t core = kAnyCore) noexcept {
            if (entry == nullptr || stack_words < config::kMinStackWords) {
                return Status::InvalidArg;
            }
            if (state_ != task_state::idle && state_ != task_state::done) {
                return Status::Busy;
            }
            if (priority >= config::kMaxPriority) priority = config::kMaxPriority - 1u;

            fn_          = entry;
            ctx_         = ctx;
            name_        = name;
            stack_words_ = stack_words;
            priority_    = priority;
            base_priority_ = priority;
            type_        = type;
            core_        = core;
            state_       = task_state::idle;
            delay_ticks_ = 0;
            wait_obj_    = nullptr;
            wait_next_   = nullptr;
            wait_prev_   = nullptr;
            wait_queue_  = nullptr;
            wait_depth_  = 0u;
            timed_out_   = false;
            deadline_armed_ = false;
            wake_pending_   = false;
            pi_wait_mutex_ = nullptr;
            pi_held_head_  = nullptr;
            stack_base_  = nullptr;
            runtime_ticks_ = 0u;
            switches_      = 0u;
            return Status::Ok;
        }

        /// Полный сброс (для статических TCB, которые нельзя пересоздать присваиванием).
        void reset() noexcept {
            sp_          = nullptr;
            fn_          = nullptr;
            name_        = nullptr;
            stack_words_ = 0;
            priority_    = 0;
            base_priority_ = 0;
            type_        = task_type::static_task;
            state_       = task_state::idle;
            ctx_         = nullptr;
            delay_ticks_ = 0;
            core_        = kAnyCore;
            wait_obj_    = nullptr;
            wait_next_   = nullptr;
            wait_prev_   = nullptr;
            wait_queue_  = nullptr;
            wait_depth_  = 0u;
            timed_out_   = false;
            deadline_armed_ = false;
            wake_pending_   = false;
            pi_wait_mutex_ = nullptr;
            pi_held_head_  = nullptr;
            stack_base_  = nullptr;
            runtime_ticks_ = 0u;
            switches_      = 0u;
        }

        void save_sp(uint32_t* sp) noexcept { sp_ = sp; }
        uint32_t* load_sp() const noexcept { return sp_; }

        /// Перевести в готовность; false, если не настроена или sp_ == nullptr.
        bool start() noexcept {
            if (fn_ == nullptr || sp_ == nullptr) return false;
            if (state_ != task_state::idle && state_ != task_state::done) return false;
            delay_ticks_ = 0;
            state_       = task_state::ready;
            timed_out_   = false;
            deadline_armed_ = false;
            wake_pending_   = false;
            return true;
        }

        void set_running() noexcept { state_ = task_state::running; }
        void set_done()    noexcept { state_ = task_state::done; }

        /// Откат неудачного add_task(): вернуть состояние и SP, сняв признаки старта.
        void restore_state(task_state previous, uint32_t* previous_sp) noexcept {
            state_          = previous;
            sp_             = previous_sp;
            delay_ticks_    = 0u;
            timed_out_      = false;
            deadline_armed_ = false;
            wake_pending_   = false;
        }

        void suspend() noexcept {
            if (state_ == task_state::running) state_ = task_state::suspended;
        }
        void resume() noexcept {
            if (state_ == task_state::suspended) state_ = task_state::ready;
        }

        bool sleep_for(uint32_t ticks) noexcept {
            if (state_ != task_state::running || ticks == 0u) return false;
            state_       = task_state::sleeping;
            delay_ticks_ = ticks;
            timed_out_   = false;
            deadline_armed_ = false;   // это сон, а не таймаут API
            return true;
        }

        bool wake_from_sleep() noexcept {
            if (state_ != task_state::sleeping) return false;
            state_       = task_state::ready;
            delay_ticks_ = 0;
            deadline_armed_ = false;
            return true;
        }

        /// Подготовка блокировки (ticks == 0 — без таймаута, blocked); очередь и
        /// снятие с процессора делает планировщик в той же критической секции.
        bool block_on(void* obj, uint32_t ticks) noexcept {
            if (state_ != task_state::running) return false;
            wait_obj_    = obj;
            delay_ticks_ = ticks;
            timed_out_   = false;
            deadline_armed_ = (ticks != 0u);
            state_       = (ticks == 0u) ? task_state::blocked : task_state::sleeping;
            return true;
        }

        bool unblock() noexcept {
            if (state_ != task_state::blocked && state_ != task_state::sleeping) return false;
            wait_obj_    = nullptr;
            state_       = task_state::ready;
            delay_ticks_ = 0;
            deadline_armed_ = false;
            return true;
        }

        bool is_waiting_on(void* obj) const noexcept {
            return wait_obj_ == obj && (is_blocked() || is_sleeping());
        }

        uint32_t delay_ticks() const noexcept { return delay_ticks_; }

        /// true, когда задержка истекла (декремент ПРЕФИКСНЫЙ: sleep_for(3) будит
        /// ровно на 3-м тике).
        bool tick_delay() noexcept { return advance_delay(1u); }

        /// Декремент на ticks тиков (для скачка времени); при ticks == 1 совпадает
        /// с tick_delay().
        bool advance_delay(uint32_t ticks) noexcept {
            if (state_ != task_state::sleeping) return false;
            if (delay_ticks_ > ticks) {
                delay_ticks_ -= ticks;
                return false;
            }
            delay_ticks_ = 0u;
            return true;
        }

        task_func   fn()          const noexcept { return fn_; }
        void*       ctx()         const noexcept { return ctx_; }
        const char* name()        const noexcept { return name_; }
        uint32_t    priority()    const noexcept { return priority_; }
        uint32_t    base_priority() const noexcept { return base_priority_; }
        uint32_t    stack_words() const noexcept { return stack_words_; }
        task_type   type()        const noexcept { return type_; }
        task_state  state()       const noexcept { return state_; }
        void*       wait_obj()    const noexcept { return wait_obj_; }
        uint32_t*   stack_base()  const noexcept { return stack_base_; }
        bool        timed_out()   const noexcept { return timed_out_; }
        bool        wake_pending() const noexcept { return wake_pending_; }
        uint64_t    runtime_ticks() const noexcept { return runtime_ticks_; }
        uint32_t    switches()    const noexcept { return switches_; }
        void        reset_stats() noexcept { runtime_ticks_ = 0u; switches_ = 0u; }

        void set_stack_base(uint32_t* base) noexcept { stack_base_ = base; }
        void set_wake_pending() noexcept { wake_pending_ = true; }
        void clear_wake_pending() noexcept { wake_pending_ = false; }

        /// Забрать пробуждение, пришедшее до входа в ожидание; true также сбрасывает
        /// признаки прошлого таймаута.
        bool consume_wake_pending() noexcept {
            if (!wake_pending_) return false;
            wake_pending_ = false;
            timed_out_ = false;
            deadline_armed_ = false;
            return true;
        }

        uint32_t    core()        const noexcept { return core_; }
        bool        is_pinned()   const noexcept { return core_ != kAnyCore; }

        bool is_ready()    const noexcept { return state_ == task_state::ready; }
        bool is_running()  const noexcept { return state_ == task_state::running; }
        bool is_sleeping() const noexcept { return state_ == task_state::sleeping; }
        bool is_blocked()  const noexcept { return state_ == task_state::blocked; }
        bool is_done()     const noexcept { return state_ == task_state::done; }
        bool is_stopped()  const noexcept {
            return state_ == task_state::done || state_ == task_state::idle;
        }
    };

    /// Очередь ожидания объекта: по приоритету (0 — высший), FIFO внутри приоритета.
    /// Отдельный тип, т.к. у задачи узел готовых/sleep занят; использует wait_next_/wait_prev_.
    class wait_queue {
        TaskHandler head_  = nullptr;
        Size        count_ = 0u;

    public:
        wait_queue() noexcept = default;
        wait_queue(const wait_queue&)            = delete;
        wait_queue& operator=(const wait_queue&) = delete;

        bool empty() const noexcept { return head_ == nullptr; }
        Size size()  const noexcept { return count_; }
        TaskHandler front() const noexcept { return head_; }

        /// Поставить задачу в очередь; false — она уже стоит в другой очереди.
        bool push(TaskHandler t) noexcept {
            if (t == nullptr || t->wait_queue_ != nullptr) return false;

            // Вставка ПОСЛЕ равных приоритетов (FIFO).
            TaskHandler* link = &head_;
            TaskHandler  prev = nullptr;
            while (*link != nullptr && (*link)->priority() <= t->priority()) {
                prev  = *link;
                link  = &(*link)->wait_next_;
            }

            t->wait_prev_  = prev;
            t->wait_next_  = *link;
            if (*link != nullptr) (*link)->wait_prev_ = t;
            *link = t;
            t->wait_queue_ = this;
            t->wait_depth_ = count_ + 1u;
            ++count_;
            return true;
        }

        bool remove(TaskHandler t) noexcept {
            if (t == nullptr || t->wait_queue_ != this) return false;

            if (t->wait_prev_ != nullptr) t->wait_prev_->wait_next_ = t->wait_next_;
            else                          head_ = t->wait_next_;
            if (t->wait_next_ != nullptr) t->wait_next_->wait_prev_ = t->wait_prev_;

            t->wait_next_  = nullptr;
            t->wait_prev_  = nullptr;
            t->wait_queue_ = nullptr;
            t->wait_depth_ = 0u;
            if (count_ > 0u) --count_;
            return true;
        }

        TaskHandler pop_highest() noexcept {
            TaskHandler t = head_;
            if (t != nullptr) (void)remove(t);
            return t;
        }

        /// Восстановить порядок после смены приоритета; вызывать под критической секцией.
        void resort() noexcept {
            TaskHandler remaining = head_;
            head_  = nullptr;
            count_ = 0u;
            while (remaining != nullptr) {
                TaskHandler t = remaining;
                remaining = t->wait_next_;
                t->wait_next_  = nullptr;
                t->wait_prev_  = nullptr;
                t->wait_queue_ = nullptr;
                t->wait_depth_ = 0u;
                (void)push(t);
            }
        }

        bool contains(const TaskHandler t) const noexcept {
            return t != nullptr && t->wait_queue_ == this;
        }

        void clear() noexcept {
            TaskHandler t = head_;
            while (t != nullptr) {
                TaskHandler next = t->wait_next_;
                t->wait_next_  = nullptr;
                t->wait_prev_  = nullptr;
                t->wait_queue_ = nullptr;
                t->wait_depth_ = 0u;
                t = next;
            }
            head_  = nullptr;
            count_ = 0u;
        }
    };

    using task_queue_list = intrusive_list<task, /*Embedded*/ true>;

    using task_registry = object_registry<task, kMaxTasks>;

}
