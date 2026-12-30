// atomic_t — единственный способ работы с атомарными переменными (std::atomic
// тянет libstdc++/libatomic, а volatile НЕ даёт атомарности).
#pragma once

namespace embed {

    /// Порядок доступа; значения совпадают с __ATOMIC_* из GCC/Clang.
    enum MemoryOrder {
        MemoryOrderRelaxed = __ATOMIC_RELAXED,
        MemoryOrderAcquire = __ATOMIC_ACQUIRE,
        MemoryOrderRelease = __ATOMIC_RELEASE,
        MemoryOrderAcqRel  = __ATOMIC_ACQ_REL,
        MemoryOrderSeqCst  = __ATOMIC_SEQ_CST
    };

    /// Атомарная переменная. Порядок по умолчанию — SeqCst; Relaxed допустим
    /// только под критической секцией или при доказанном отсутствии гонки. T —
    /// тривиально копируемый, не шире машинного слова (иначе libatomic).
    template <typename T>
    class atomic_t {
        volatile T v_{};

        /// При неудаче в expected попадает фактическое значение.
        bool cas(T& expected, T desired, bool weak,
                 MemoryOrder success, MemoryOrder failure) noexcept {
            T exp = expected;
            const bool ok = __atomic_compare_exchange_n(
                &v_, &exp, desired, weak,
                static_cast<int>(success), static_cast<int>(failure));
            if (!ok) expected = exp;
            return ok;
        }

    public:
        using value_type = T;

        static_assert(__is_trivially_copyable(T),
                      "atomic_t: T обязан быть тривиально копируемым — "
                      "иначе __atomic_* не даст атомарности");
        static_assert(sizeof(T) <= sizeof(void*),
                      "atomic_t: тип шире машинного слова не lock-free — "
                      "используйте Lock");

        // constexpr: глобальный atomic_t обязан попадать в .bss статически.
        constexpr atomic_t() noexcept = default;
        constexpr explicit atomic_t(T desired) noexcept : v_(desired) {}

        atomic_t(const atomic_t&)            = delete;
        atomic_t& operator=(const atomic_t&) = delete;

        /// Порядок SeqCst: «тихий» оператор не должен ослаблять синхронизацию.
        T operator=(T desired) noexcept {
            store(desired, MemoryOrderSeqCst);
            return desired;
        }

        T load(MemoryOrder mo = MemoryOrderSeqCst) const noexcept {
            return __atomic_load_n(&v_, static_cast<int>(mo));
        }

        void store(T desired, MemoryOrder mo = MemoryOrderSeqCst) noexcept {
            __atomic_store_n(&v_, desired, static_cast<int>(mo));
        }

        T exchange(T desired, MemoryOrder mo = MemoryOrderSeqCst) noexcept {
            return __atomic_exchange_n(&v_, desired, static_cast<int>(mo));
        }

        /// Слабая CAS: на LL/SC вправе вернуть false без изменения — только в цикле;
        /// без цикла нужна strong.
        bool compare_exchange_weak(T& expected, T desired,
                                   MemoryOrder success = MemoryOrderSeqCst,
                                   MemoryOrder failure = MemoryOrderSeqCst) noexcept {
            return cas(expected, desired, true, success, failure);
        }

        /// Сильная CAS: false только если значение не совпало.
        bool compare_exchange_strong(T& expected, T desired,
                                     MemoryOrder success = MemoryOrderSeqCst,
                                     MemoryOrder failure = MemoryOrderSeqCst) noexcept {
            return cas(expected, desired, false, success, failure);
        }

        /// Возвращает ПРЕЖНЕЕ значение (как std::atomic::fetch_add).
        T fetch_add(T arg, MemoryOrder mo = MemoryOrderSeqCst) noexcept {
            return __atomic_fetch_add(&v_, arg, static_cast<int>(mo));
        }

        T fetch_sub(T arg, MemoryOrder mo = MemoryOrderSeqCst) noexcept {
            return __atomic_fetch_sub(&v_, arg, static_cast<int>(mo));
        }

        T fetch_and(T arg, MemoryOrder mo = MemoryOrderSeqCst) noexcept {
            return __atomic_fetch_and(&v_, arg, static_cast<int>(mo));
        }

        T fetch_or(T arg, MemoryOrder mo = MemoryOrderSeqCst) noexcept {
            return __atomic_fetch_or(&v_, arg, static_cast<int>(mo));
        }

        T fetch_xor(T arg, MemoryOrder mo = MemoryOrderSeqCst) noexcept {
            return __atomic_fetch_xor(&v_, arg, static_cast<int>(mo));
        }

        // Порядок у операторов — SeqCst.
        T operator++()    noexcept { return fetch_add(T(1)) + T(1); }
        T operator++(int) noexcept { return fetch_add(T(1)); }
        T operator--()    noexcept { return fetch_sub(T(1)) - T(1); }
        T operator--(int) noexcept { return fetch_sub(T(1)); }

        T operator+=(T arg) noexcept { return fetch_add(arg) + arg; }
        T operator-=(T arg) noexcept { return fetch_sub(arg) - arg; }
        T operator&=(T arg) noexcept { return fetch_and(arg) & arg; }
        T operator|=(T arg) noexcept { return fetch_or(arg)  | arg; }
        T operator^=(T arg) noexcept { return fetch_xor(arg) ^ arg; }
    };

    using atomic_bool = atomic_t<bool>;

}
