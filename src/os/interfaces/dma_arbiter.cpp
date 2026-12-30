// Состояние очереди меняют задача и ISR — все переходы под критической секцией.
// dispatching_ защищает от рекурсии, если job.start() завершил работу синхронно.
#include "dma_arbiter.hpp"
#include "../async/async_kernel.hpp"   // kernel::has_time/time_ms — для замеров

namespace embed {

DmaArbiter& DmaArbiter::instance() noexcept {
// Статический POD: Meyers-singleton требует __cxa_guard_*, которых нет при -nostdlib.
    static DmaArbiter arbiter;
    return arbiter;
}


Status DmaArbiter::submit(const DmaJob& job, DmaTicket& out) noexcept {
    return submitLocked(job, /*timeout_ms*/ 0u, out);
}

Status DmaArbiter::run(const DmaJob& job, uint32_t timeout_ms, Size& transferred) noexcept {
    transferred = 0u;

    DmaTicket t;
    const Status st = submitLocked(job, timeout_ms, t);
    if (st != Status::Ok) return st;

// Ждём завершения (или таймаута).
    slots_[t.slot].done.wait();

    const Status result = slots_[t.slot].result;
    transferred = slots_[t.slot].transferred;
    release(t);
    return result;
}

Status DmaArbiter::submitLocked(const DmaJob& job, uint32_t timeout_ms,
                                DmaTicket& out) noexcept {
    out = DmaTicket{};

    if (job.start == nullptr || job.owner == nullptr) return Status::InvalidArg;
    if (job.tx == config::DmaRequest::None && job.rx == config::DmaRequest::None) {
        return Status::InvalidArg;
    }

    DmaManager& mgr = DmaManager::instance();
    if (!mgr.is_initialized() && mgr.init() != Status::Ok) return Status::Fault;

    Lock lock;

    Slot* slot = nullptr;
    for (auto& s : slots_) {
        if (s.state == State::Free) { slot = &s; break; }
    }
    if (slot == nullptr) {
        ++stats_.overflow;
        return Status::NoMemory;
    }

    slot->job         = job;
    slot->result      = Status::Busy;
    slot->transferred = 0u;
    slot->started     = false;
    slot->tx_ch       = DmaChannel{};
    slot->rx_ch       = DmaChannel{};
    slot->wait_ms     = 0u;
    slot->queued_ms   = async::kernel::has_time()
                      ? static_cast<uint32_t>(async::kernel::time_ms()) : 0u;
    slot->order       = ++order_;
    slot->state       = State::Queued;

// Таймаут считается от приёма работы и включает ожидание в очереди.
    slot->done.reset(timeout_ms == 0u ? async::WaitPolicy::Forever
                                      : async::WaitPolicy::Timeout,
                     timeout_ms, &onDone, slot);
    slot->done.begin();

    ++stats_.submitted;

    out.slot = static_cast<uint16_t>(slot - slots_);
    out.seq  = slot->seq;

    dispatchLocked();
    return Status::Ok;
}

void DmaArbiter::waitDone(DmaTicket t) noexcept {
    Lock lock;
    Slot* s = find(t);
    if (s == nullptr) return;
    if (s->state == State::Done) return;

// Ждать без критической секции: иначе обработчик DMA не завершит работу.
    unlock_early(lock);
    s->done.wait();
}


bool DmaArbiter::ready(DmaTicket t) const noexcept {
    const Slot* s = find(t);
    return s != nullptr && s->state == State::Done;
}

DmaArbiter::State DmaArbiter::state(DmaTicket t) const noexcept {
    const Slot* s = find(t);
    return (s != nullptr) ? s->state : State::Free;
}

Status DmaArbiter::status(DmaTicket t) const noexcept {
    const Slot* s = find(t);
    return (s != nullptr) ? s->result : Status::InvalidArg;
}

Size DmaArbiter::transferred(DmaTicket t) const noexcept {
    const Slot* s = find(t);
    return (s != nullptr) ? s->transferred : 0u;
}

Status DmaArbiter::cancel(DmaTicket t) noexcept {
    Lock lock;

    Slot* s = find(t);
    if (s == nullptr) return Status::InvalidArg;

    if (s->state == State::Queued) {
// Ещё не начинали: снимаем из очереди.
        s->result = Status::Aborted;
        s->state  = State::Done;
        ++stats_.cancelled;
        need_dispatch_ = true;
        dispatchLocked();
        return Status::Ok;
    }

    if (s->state == State::Running) {
// Работу снимает драйвер; он вызовет завершение, которое освободит каналы.
        if (s->job.cancel != nullptr) s->job.cancel(s->job.ctx);

        if (s->state == State::Running) {
// Драйвер не завершил сам — отпускаем каналы и закрываем работу.
            settle(*s, Status::Aborted, s->transferred);
        }
        return Status::Ok;
    }

    return Status::Ok;      // уже завершена
}

void DmaArbiter::release(DmaTicket t) noexcept {
    Lock lock;

    Slot* s = find(t);
    if (s == nullptr) return;

    if (s->state == State::Running) {
// Сначала cancel() и дождаться, нельзя забывать работу на середине.
        return;
    }

    if (s->state == State::Queued) {
// Ещё не начинали: каналов не держит.
        ++stats_.cancelled;
    }

    s->job         = DmaJob{};
    s->result      = Status::Busy;
    s->transferred = 0u;
    s->started     = false;
    s->wait_ms     = 0u;
    ++s->seq;                      // поколение: старый билет больше не действителен
    s->state       = State::Free;
}


void DmaArbiter::dispatchLocked() noexcept {
    if (dispatching_) {
// Мы внутри запуска работы: следующий проход сделает внешний цикл.
        need_dispatch_ = true;
        return;
    }

    dispatching_ = true;
    do {
        need_dispatch_ = false;
        while (startNextLocked()) { /* запускаем, пока есть готовые */ }
    } while (need_dispatch_);
    dispatching_ = false;
}

bool DmaArbiter::channelsFree(const DmaJob& job) const noexcept {
    const DmaManager& mgr = DmaManager::instance();

    if (job.tx != config::DmaRequest::None && !mgr.channelAvailable(job.tx)) return false;
    if (job.rx != config::DmaRequest::None && !mgr.channelAvailable(job.rx)) return false;
    return true;
}

bool DmaArbiter::ownerBusy(const void* owner) const noexcept {
    for (const auto& s : slots_) {
        if (s.state == State::Running && s.job.owner == owner) return true;
    }
    return false;
}

bool DmaArbiter::startNextLocked() noexcept {
// Берём самую раннюю работу; занятость одного канала не блокирует остальные.
    Slot* best = nullptr;
    for (auto& s : slots_) {
        if (s.state != State::Queued) continue;
        if (ownerBusy(s.job.owner)) continue;
        if (!channelsFree(s.job)) continue;
        if (best == nullptr || s.order < best->order) best = &s;
    }
    if (best == nullptr) return false;
    return startSlotLocked(*best);
}

bool DmaArbiter::acquireChannels(Slot& s) noexcept {
    DmaManager& mgr = DmaManager::instance();

    if (s.job.tx != config::DmaRequest::None) {
        if (mgr.acquire(s.job.tx, s.tx_ch) != Status::Ok) return false;
    }
    if (s.job.rx != config::DmaRequest::None) {
        if (mgr.acquire(s.job.rx, s.rx_ch) != Status::Ok) {
// Второй канал не дали — отпускаем первый, работа остаётся в очереди целой.
            if (s.tx_ch.valid()) (void)mgr.release(s.tx_ch);
            s.tx_ch = DmaChannel{};
            return false;
        }
    }
    return true;
}

void DmaArbiter::releaseChannels(Slot& s) noexcept {
    DmaManager& mgr = DmaManager::instance();

    if (s.tx_ch.valid()) { (void)mgr.release(s.tx_ch); s.tx_ch = DmaChannel{}; }
    if (s.rx_ch.valid()) { (void)mgr.release(s.rx_ch); s.rx_ch = DmaChannel{}; }
}

bool DmaArbiter::startSlotLocked(Slot& s) noexcept {
    if (!acquireChannels(s)) return false;

    s.state   = State::Running;
    s.started = true;
    ++stats_.started;

// Сколько работа ждала канал.
    if (async::kernel::has_time()) {
        s.wait_ms = static_cast<uint32_t>(async::kernel::time_ms()) - s.queued_ms;
        if (s.wait_ms > stats_.max_wait_ms) stats_.max_wait_ms = s.wait_ms;
    }

    const Status st = s.job.start(s.job.ctx, s.done);

// Работа могла завершиться внутри start() (например NACK) — её уже закрыл settle().
    if (s.state != State::Running) return true;

    if (st != Status::Ok) {
        releaseChannels(s);
        ++stats_.failed;
        s.result = st;
        s.state  = State::Done;
        return true;
    }
    return true;
}


void DmaArbiter::onDone(const async::Completion& result, void* arg) noexcept {
    if (arg == nullptr) return;
    auto* s = static_cast<Slot*>(arg);
    instance().settle(*s, result.status, result.transferred);
}

void DmaArbiter::settle(Slot& s, Status st, Size n) noexcept {
    Lock lock;

    if (s.state == State::Done || s.state == State::Free) return;

    s.result      = st;
    s.transferred = n;

    if (s.started) {
// Таймаут: снять обмен должен драйвер. Aborted приходит от драйвера — повторно cancel() не звать.
        if (st == Status::Timeout && s.job.cancel != nullptr) {
            s.job.cancel(s.job.ctx);
        }
        releaseChannels(s);
    }

    if (st == Status::Ok)      ++stats_.completed;
    else if (st != Status::Aborted && st != Status::Timeout) ++stats_.failed;
    if (st == Status::Aborted || st == Status::Timeout) ++stats_.cancelled;

    s.state = State::Done;

    need_dispatch_ = true;
    dispatchLocked();
}


DmaArbiter::Stats DmaArbiter::stats() const noexcept {
    Stats out = stats_;
    out.queued  = 0u;
    out.running = 0u;
    for (const auto& s : slots_) {
        if (s.state == State::Queued)  ++out.queued;
        if (s.state == State::Running) ++out.running;
    }
    return out;
}

Size DmaArbiter::queued() const noexcept {
    Size n = 0u;
    for (const auto& s : slots_) {
        if (s.state == State::Queued) ++n;
    }
    return n;
}

DmaArbiter::Slot* DmaArbiter::find(DmaTicket t) noexcept {
    if (!t.valid() || t.slot >= config::DMA_ARBITER_JOBS) return nullptr;
    Slot& s = slots_[t.slot];
    if (s.state == State::Free || s.seq != t.seq) return nullptr;
    return &s;
}

const DmaArbiter::Slot* DmaArbiter::find(DmaTicket t) const noexcept {
    if (!t.valid() || t.slot >= config::DMA_ARBITER_JOBS) return nullptr;
    const Slot& s = slots_[t.slot];
    if (s.state == State::Free || s.seq != t.seq) return nullptr;
    return &s;
}

} // namespace embed
