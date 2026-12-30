#pragma once
// Арбитр каналов DMA: работы ждут занятый канал (F1: USART1_TX и I2C2_TX делят DMA1 Ch4).
// ctx и буферы обязаны жить до завершения работы.
#include "../common.hpp"
#include "../config/dma_config.hpp"
#include "dma_manager.hpp"
#include "../async/async_completion.hpp"

namespace embed {

/// Запуск работы: каналы уже удерживаются арбитром.
using DmaStartFn = Status (*)(void* ctx, async::completion& token) noexcept;

using DmaCancelFn = void (*)(void* ctx) noexcept;

struct DmaJob {
    config::DmaRequest tx = config::DmaRequest::None;
    config::DmaRequest rx = config::DmaRequest::None;

/// Владелец-интерфейс: на нём не более одной работы.
    void*       owner  = nullptr;
    DmaStartFn  start  = nullptr;
    DmaCancelFn cancel = nullptr;
/// Параметры работы; живут до её завершения.
    void*       ctx    = nullptr;
    const char* name   = nullptr;
};

/// Билет: слот очереди + поколение (защита от использования после освобождения).
struct DmaTicket {
    static constexpr uint16_t kInvalidSlot = 0xFFFFu;

    uint16_t slot = kInvalidSlot;
    uint16_t seq  = 0u;

    constexpr bool valid() const noexcept { return slot != kInvalidSlot; }
};

class DmaArbiter {
public:
    enum class State : uint8_t {
        Free = 0,   ///< слот свободен
        Queued,     ///< принята, ждёт канал
        Running,    ///< обмен идёт
        Done,       ///< завершена, результат в status()/transferred()
    };

    struct Stats {
        uint32_t submitted = 0u;
        uint32_t started   = 0u;
        uint32_t completed = 0u;
        uint32_t failed    = 0u;
        uint32_t cancelled = 0u;
        uint32_t overflow  = 0u;   ///< отказов из-за полной очереди
        uint32_t max_wait_ms = 0u;
        uint16_t queued  = 0u;
        uint16_t running = 0u;
    };

    static DmaArbiter& instance() noexcept;


/// Принять работу асинхронно (можно из прерывания). Ok | NoMemory | InvalidArg.
    Status submit(const DmaJob& job, DmaTicket& out) noexcept;

/// Принять работу и дождаться завершения; timeout_ms включает ожидание в очереди.
/// При истечении срока работа отменяется, слот освобождается только после
/// подтверждения остановки драйвером (post(Aborted)/post(Ok)).
/// Только из задачи: из ISR использовать submit().
    Status run(const DmaJob& job, uint32_t timeout_ms, Size& transferred) noexcept;

    void waitDone(DmaTicket t) noexcept;


    bool   ready(DmaTicket t) const noexcept;
    State  state(DmaTicket t) const noexcept;
    Status status(DmaTicket t) const noexcept;
    Size   transferred(DmaTicket t) const noexcept;

/// Снять работу: из очереди сразу, в работе — через cancel() драйвера.
    Status cancel(DmaTicket t) noexcept;

/// Освободить слот (обязательно после submit()+ожидания, иначе очередь заполнится).
    void release(DmaTicket t) noexcept;


    Stats stats() const noexcept;
/// Сколько работ ждёт канал.
    Size  queued() const noexcept;
    static constexpr Size static_bytes() noexcept {
        return sizeof(DmaArbiter);
    }

private:
/// Слот: объект завершения живёт здесь, а не на стеке.
    struct Slot {
        State              state = State::Free;
        DmaJob             job{};
        async::completion  done{};
        DmaChannel         tx_ch{};
        DmaChannel         rx_ch{};
        Status             result = Status::Busy;
        Size               transferred = 0u;
        uint32_t           order = 0u;
        uint32_t           queued_ms = 0u;
        uint32_t           wait_ms = 0u;
        bool               started = false;
        uint16_t           seq = 0u;
    };

    DmaArbiter() noexcept = default;

    DmaArbiter(const DmaArbiter&)            = delete;
    DmaArbiter& operator=(const DmaArbiter&) = delete;

    Status submitLocked(const DmaJob& job, DmaTicket& out) noexcept;

    /// Дедлайн run(): отменить работу (если она в обмене) и дождаться её
    /// остановки. Возвращает результат, с которым нужно завершить run().
    Status timeoutWait(DmaTicket t, Size& transferred) noexcept;

    void dispatchLocked() noexcept;
    bool startNextLocked() noexcept;
    bool startSlotLocked(Slot& s) noexcept;

    bool channelsFree(const DmaJob& job) const noexcept;
    bool acquireChannels(Slot& s) noexcept;
    void releaseChannels(Slot& s) noexcept;
    bool ownerBusy(const void* owner) const noexcept;

    static void onDone(const async::Completion& result, void* arg) noexcept;
    void settle(Slot& s, Status st, Size n) noexcept;

    Slot*       find(DmaTicket t)       noexcept;
    const Slot* find(DmaTicket t) const noexcept;

    Slot     slots_[config::DMA_ARBITER_JOBS]{};
    uint32_t order_        = 0u;
    bool     dispatching_  = false;
    bool     need_dispatch_ = false;
    Stats    stats_{};
};

} // namespace embed
