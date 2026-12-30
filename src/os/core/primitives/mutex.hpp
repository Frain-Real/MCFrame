#pragma once

#include "types.hpp"
#include "../../common.hpp"
#include "../task/task.hpp"       // wait_queue + TaskHandler
#include <cstdint>

namespace embed {

/// Операции планировщика (sheduler.cpp); объявлены здесь, чтобы примитивы не тянули
/// весь заголовок планировщика.
namespace sched_api {
    /// Текущая задача или nullptr.
    TaskHandler current() noexcept;

    /// Монотонное время в тиках: база АБСОЛЮТНЫХ таймаутов.
    uint64_t now_ticks() noexcept;

    /// Заблокировать текущую задачу без очереди; ticks == 0 — без таймаута.
    Status block_on(void* obj, uint32_t ticks) noexcept;

    /// Заблокировать текущую задачу, УЖЕ стоя под lock и проверив предикат: ставит в
    /// очередь, снимает с процессора и делает unlock_early() перед yield(), чтобы
    /// проверка и сон были одной операцией. ticks — остаток до дедлайна.
    Status block_on_locked(Lock& lock, wait_queue& q, void* obj,
                           uint32_t ticks) noexcept;

    /// Разбудить самую приоритетную задачу из очереди q.
    bool unblock_one(wait_queue& q) noexcept;

    /// Разбудить всех из q (каждый перепроверит предикат).
    Size unblock_all(wait_queue& q) noexcept;

    /// Разбудить первую задачу, ждущую на obj.
    bool unblock_one(void* obj) noexcept;

    /// Разбудить конкретную задачу (для асинхронных операций).
    bool wake(TaskHandler t) noexcept;

    void yield() noexcept;

    /// Приоритеты: set_priority меняет назначенный и действующий,
    /// set_effective_priority — только действующий (PI/ceiling).
    Status set_priority(TaskHandler t, uint32_t priority) noexcept;
    Status set_effective_priority(TaskHandler t, uint32_t priority) noexcept;
} // namespace sched_api

/// «Потолок приоритета не задан».
inline constexpr uint32_t kNoCeiling = 0xFFFFFFFFu;

namespace pi {
    /// Действующий приоритет с учётом base, потолков и PI-подъёма ожидающими.
    uint32_t compute_target(TaskHandler t) noexcept;
    /// Пересчитать задачу и propagate PI-подъём вверх по цепочке владельцев.
    void refresh_task(TaskHandler t) noexcept;
    /// Пересчитать владельца мьютекса (после изменения очереди ожидания).
    void refresh_owner(mutex& m) noexcept;
    /// Пропустить PI-подъём от задачи t вверх по цепочке её владельцев
    /// (действующий приоритет самой t уже обновлён).
    void propagate_chain(TaskHandler t) noexcept;
} // namespace pi

/// Мьютекс: приоритетная очередь ожидания, наследование приоритета и потолок.
/// Ограничение: одноуровневое наследование — вложенные мьютексы с разными
/// потолками могут временно оставить приоритет выше базового.
class mutex {
    TaskHandler owner_ = nullptr;
    uint32_t    depth_ = 0;
    bool        recursive_ = false;

    uint32_t    ceiling_ = kNoCeiling;
    // Узел в цепочке удерживаемых задач-владельцем мьютексов.
    mutex*      pi_next_ = nullptr;

    wait_queue  waiters_;

    friend uint32_t pi::compute_target(TaskHandler t) noexcept;
    friend void pi::refresh_task(TaskHandler t) noexcept;
    friend void pi::refresh_owner(mutex& m) noexcept;
    friend void pi::propagate_chain(TaskHandler t) noexcept;
    friend void pi::task_priority_changed(TaskHandler t) noexcept;

    void link_owner(TaskHandler self) noexcept {
        pi_next_ = self->pi_held_head_;
        self->pi_held_head_ = this;
        pi::refresh_task(self);
    }

    void unlink_owner(TaskHandler self) noexcept {
        mutex** pp = &self->pi_held_head_;
        while (*pp != nullptr) {
            if (*pp == this) {
                *pp = pi_next_;
                break;
            }
            pp = &(*pp)->pi_next_;
        }
        pi_next_ = nullptr;
    }

    /// Владелец наследует приоритет ожидающего, если тот выше.
    void boost_owner(TaskHandler self) noexcept {
        if (owner_ == nullptr || owner_ == self) return;
        uint32_t target = pi::compute_target(owner_);
        if (self->priority_ < target) target = self->priority_;
        if (target != owner_->priority_) {
            (void)sched_api::set_effective_priority(owner_, target);
            // Владелец сам может ждать другой мьютекс: поднимаем и его
            // владельца, иначе вложенная PI-цепочка остаётся без подъёма.
            pi::propagate_chain(owner_);
        }
    }

public:
    explicit mutex(bool recursive = false,
                   uint32_t ceiling = kNoCeiling) noexcept
        : recursive_(recursive), ceiling_(ceiling) {}
    mutex(const mutex&)            = delete;
    mutex& operator=(const mutex&) = delete;

    /// Захват. ticks == 0 — без таймаута, иначе АБСОЛЮТНЫЙ дедлайн (ложные
    /// пробуждения не продлевают ожидание).
    Status lock(uint32_t ticks = 0) noexcept {
        const uint64_t deadline = (ticks != 0u)
            ? (sched_api::now_ticks() + static_cast<uint64_t>(ticks))
            : 0u;

        for (;;) {
            Lock l;
            TaskHandler self = sched_api::current();
            if (self == nullptr) return Status::Unavailable;

            if (owner_ == nullptr) {
                owner_ = self;
                depth_ = 1u;
                link_owner(self);
                return Status::Ok;
            }
            if (recursive_ && owner_ == self) {
                ++depth_;
                return Status::Ok;
            }

            uint32_t remaining = 0u;
            if (deadline != 0u) {
                const uint64_t now = sched_api::now_ticks();
                if (now >= deadline) {
                    // Срок истёк до постановки в очередь — ожидающего нет.
                    pi::refresh_owner(*this);
                    return Status::Timeout;
                }
                const uint64_t left = deadline - now;
                remaining = (left > 0xFFFFFFFFu)
                    ? 0xFFFFFFFFu
                    : static_cast<uint32_t>(left);
            }

            // Поднимаем приоритет владельца ДО сна: иначе он может быть вытеснен.
            boost_owner(self);

            self->pi_wait_mutex_ = this;
            const Status st = sched_api::block_on_locked(l, waiters_, this, remaining);
            self->pi_wait_mutex_ = nullptr;
            // Ожидающий уже вне очереди — пересчитать владельца.
            pi::refresh_owner(*this);
            if (st != Status::Ok) return st;
        }
    }

    bool try_lock() noexcept {
        Lock l;
        TaskHandler self = sched_api::current();
        if (self == nullptr) return false;
        if (owner_ == nullptr) {
            owner_ = self;
            depth_ = 1u;
            link_owner(self);
            return true;
        }
        if (recursive_ && owner_ == self) {
            ++depth_;
            return true;
        }
        return false;
    }

    void unlock() noexcept {
        Lock l;
        if (depth_ == 0u) return;
        // Разблокировать может только владелец.
        if (owner_ == nullptr || sched_api::current() != owner_) return;
        if (--depth_ != 0u) return;

        TaskHandler self = owner_;
        // Снимаем удержание и восстанавливаем приоритет по текущей базе,
        // оставшимся мьютексам и их ожидающим.
        unlink_owner(self);
        owner_ = nullptr;
        pi::refresh_task(self);

        // Очередь под тем же Lock: сигнал не проскочит между снятием владельца и wake.
        if (!waiters_.empty()) {
            (void)sched_api::unblock_one(waiters_);
        }
    }

    TaskHandler owner() const noexcept { return owner_; }
    bool locked() const noexcept { return owner_ != nullptr; }
    Size waiters() const noexcept { return waiters_.size(); }
};

template <typename M = mutex>
class lock_guard {
    M&      m_;
    bool    owns_ = false;
public:
    explicit lock_guard(M& m) noexcept : m_(m) { owns_ = (m_.lock() == Status::Ok); }
    ~lock_guard() noexcept { if (owns_) m_.unlock(); }

    lock_guard(const lock_guard&)            = delete;
    lock_guard& operator=(const lock_guard&) = delete;

    bool owns() const noexcept { return owns_; }
};


namespace pi {
    inline uint32_t compute_target(TaskHandler t) noexcept {
        if (t == nullptr) return 0;
        uint32_t target = t->base_priority_;
        for (mutex* m = t->pi_held_head_; m != nullptr; m = m->pi_next_) {
            if (m->ceiling_ != kNoCeiling && target > m->ceiling_) {
                target = m->ceiling_;
            }
            if (!m->waiters_.empty()) {
                TaskHandler top = m->waiters_.front();
                if (top != nullptr && top->priority_ < target) {
                    target = top->priority_;
                }
            }
        }
        return target;
    }

    inline void refresh_task(TaskHandler t) noexcept {
        if (t == nullptr) return;
        TaskHandler cur = t;
        for (uint32_t guard = 0; guard < kMaxTasks && cur != nullptr; ++guard) {
            const uint32_t target = compute_target(cur);
            if (cur->priority_ == target) break;
            (void)sched_api::set_effective_priority(cur, target);
            mutex* w = cur->pi_wait_mutex_;
            if (w == nullptr || w->owner_ == nullptr || w->owner_ == cur) break;
            cur = w->owner_;
        }
    }

    inline void refresh_owner(mutex& m) noexcept {
        if (m.owner_ != nullptr) refresh_task(m.owner_);
    }

    inline void propagate_chain(TaskHandler t) noexcept {
        TaskHandler cur = t;
        for (uint32_t guard = 0; guard < kMaxTasks && cur != nullptr; ++guard) {
            mutex* w = cur->pi_wait_mutex_;
            if (w == nullptr || w->owner_ == nullptr || w->owner_ == cur) break;
            TaskHandler o = w->owner_;
            const uint32_t ot = compute_target(o);
            if (o->priority_ == ot) break;
            (void)sched_api::set_effective_priority(o, ot);
            cur = o;
        }
    }

    inline void task_priority_changed(TaskHandler t) noexcept {
        if (t == nullptr) return;
        const uint32_t target = compute_target(t);
        if (t->priority_ != target) {
            (void)sched_api::set_effective_priority(t, target);
        }
        // Даже если действующий приоритет не изменился, смена базы ожидающего
        // влияет на владельца мьютекса, на котором задача стоит.
        propagate_chain(t);
    }
} // namespace pi

}
