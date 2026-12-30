#pragma once
#include <cstdint>
#include "types.hpp"
#include "../../common.hpp"
#include "mutex.hpp"     // sched_api, wait_queue

namespace embed {

    enum class sem_type {
        binary,
        counting
    };

    /// Семафор: приоритетная очередь ожидания и одна критическая секция на проверку и
    /// сон, поэтому signal_from_isr() не теряется. Счётчик atomic_t: value() читается
    /// без Lock, signal_from_isr() может идти из прерывания.
    template <sem_type Type, uint32_t MaxCount = 1>
    class semaphore {
        static_assert(MaxCount >= 1u, "semaphore: MaxCount must be >= 1");

        atomic_t<uint32_t> count_{0u};
        wait_queue         waiters_;

        static constexpr bool is_binary() noexcept { return Type == sem_type::binary; }

        /// Забрать ресурс (1 -> 0 / count-1). Только под Lock.
        void take_locked() noexcept {
            if (is_binary()) count_.store(0u, MemoryOrderRelaxed);
            else             (void)count_.fetch_sub(1u, MemoryOrderRelaxed);
        }

        uint32_t count_locked() const noexcept {
            return count_.load(MemoryOrderRelaxed);
        }

        /// Остаток до абсолютного дедлайна; 0 — истёк или deadline == 0 («без таймаута»).
        static uint32_t remaining_ticks(uint64_t deadline) noexcept {
            if (deadline == 0u) return 0u;
            const uint64_t now = sched_api::now_ticks();
            if (now >= deadline) return 0u;
            const uint64_t left = deadline - now;
            return (left > 0xFFFFFFFFu)
                ? 0xFFFFFFFFu
                : static_cast<uint32_t>(left);
        }

        /// Отдать ресурс ожидающему или положить в счётчик. Только под Lock: иначе
        /// сигнал между проверкой очереди и сном теряется.
        void give_locked() noexcept {
            if (!waiters_.empty()) (void)sched_api::unblock_one(waiters_);
            // Проснувшаяся задача перепроверит счётчик: поднимаем его под тем же
            // Lock до того, как она возобновится.
            put_locked();
        }

        /// Положить ресурс в счётчик. Только под Lock.
        void put_locked() noexcept {
            if (is_binary()) {
                // Бинарный семафор хранит только «есть событие», выше 1 не растёт.
                count_.store(1u, MemoryOrderRelease);
            } else if (count_locked() < MaxCount) {
                (void)count_.fetch_add(1u, MemoryOrderRelease);
            }
        }

    public:
        semaphore() noexcept = default;
        semaphore(const semaphore&)            = delete;
        semaphore& operator=(const semaphore&) = delete;

        /// Опустить семафор. ticks == 0 — без таймаута, иначе АБСОЛЮТНЫЙ дедлайн.
        Status wait(uint32_t ticks = 0) noexcept {
            const uint64_t deadline = (ticks != 0u)
                ? (sched_api::now_ticks() + static_cast<uint64_t>(ticks))
                : 0u;

            for (;;) {
                Lock l;

                TaskHandler self = sched_api::current();
                if (self == nullptr) return Status::Unavailable;

                if (count_locked() > 0u) {
                    take_locked();
                    return Status::Ok;
                }

                if (deadline != 0u) {
                    const uint32_t left = remaining_ticks(deadline);
                    if (left == 0u) return Status::Timeout;
                    const Status st =
                        sched_api::block_on_locked(l, waiters_, this, left);
                    if (st != Status::Ok) return st;
                } else {
                    const Status st =
                        sched_api::block_on_locked(l, waiters_, this, 0u);
                    if (st != Status::Ok) return st;
                }
            }
        }

        bool try_wait() noexcept {
            Lock l;
            if (count_locked() == 0u) return false;
            take_locked();
            return true;
        }

        void signal() noexcept {
            Lock l;
            give_locked();
        }

        /// Сигнал из прерывания. Lock здесь безопасен и обязателен: critical_enter()
        /// возвращает PRIMASK (в ISR это 1), critical_exit() восстанавливает его —
        /// общая секция с задачей не даёт потерять сигнал.
        void signal_from_isr() noexcept {
            Lock l;
            give_locked();
        }

        /// Текущее значение; Acquire, т.к. читается вне критической секции.
        uint32_t value() const noexcept {
            return count_.load(MemoryOrderAcquire);
        }

        Size waiters() const noexcept { return waiters_.size(); }
    };

}
