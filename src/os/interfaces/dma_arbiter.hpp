#pragma once
// Арбитр каналов DMA: работа встаёт в очередь, если канал занят другим интерфейсом
// (на F1 USART1_TX и I2C2_TX делят DMA1 Ch4). Каналы работы захватываются разом,
// работы с разными каналами идут параллельно; у владельца — не более одной работы.
// ВАЖНО: ctx и буферы обязаны жить до завершения работы.
#include "../common.hpp"
#include "../config/dma_config.hpp"
#include "dma_manager.hpp"
#include "../async/async_completion.hpp"

namespace embed {

/// Запуск работы: каналы уже удерживаются арбитром.
using DmaStartFn = Status (*)(void* ctx, async::completion& token) noexcept;

/// Снятие работы (обычно driver.abort()).
using DmaCancelFn = void (*)(void* ctx) noexcept;

/// Описание работы: один обмен; каналы берутся из config::mappings.
struct DmaJob {
/// Канал передачи: None, если передача не нужна.
    config::DmaRequest tx = config::DmaRequest::None;
/// Канал приёма; оба канала занимаются разом (нужно для I2C writeRead).
    config::DmaRequest rx = config::DmaRequest::None;

/// Владелец-интерфейс: на нём не более одной работы.
    void*       owner  = nullptr;
    DmaStartFn  start  = nullptr;
    DmaCancelFn cancel = nullptr;
/// Параметры работы; живут до её завершения.
    void*       ctx    = nullptr;
/// Имя для диагностики.
    const char* name   = nullptr;
};

/// Билет: слот очереди + поколение (защита от использования после освобождения).
struct DmaTicket {
    static constexpr uint16_t kInvalidSlot = 0xFFFFu;

    uint16_t slot = kInvalidSlot;
    uint16_t seq  = 0u;

    constexpr bool valid() const noexcept { return slot != kInvalidSlot; }
};

/// Единственный экземпляр, вся память статическая.
class DmaArbiter {
public:
/// Состояние работы.
    enum class State : uint8_t {
        Free = 0,   ///< слот свободен
        Queued,     ///< принята, ждёт канал
        Running,    ///< обмен идёт
        Done,       ///< завершена, результат в status()/transferred()
    };

/// Диагностика.
    struct Stats {
        uint32_t submitted = 0u;   ///< всего принято работ
        uint32_t started   = 0u;   ///< из них дошло до обмена
        uint32_t completed = 0u;   ///< завершилось успешно
        uint32_t failed    = 0u;   ///< завершилось ошибкой
        uint32_t cancelled = 0u;   ///< снято до завершения
        uint32_t overflow  = 0u;   ///< отказов из-за полной очереди
        uint32_t max_wait_ms = 0u; ///< худшее ожидание канала, мс
        uint16_t queued  = 0u;     ///< сейчас в очереди
        uint16_t running = 0u;     ///< сейчас в работе
    };

    static DmaArbiter& instance() noexcept;


/// Принять работу асинхронно (можно из прерывания). Ok | NoMemory | InvalidArg.
    Status submit(const DmaJob& job, DmaTicket& out) noexcept;

/// Принять работу и дождаться завершения; timeout_ms включает ожидание в очереди.
/// Только из задачи: из ISR использовать submit().
    Status run(const DmaJob& job, uint32_t timeout_ms, Size& transferred) noexcept;

/// Дождаться завершения принятой работы (без таймаута).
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
/// Размер арбитра в байтах (для отчёта о RAM).
    static constexpr Size static_bytes() noexcept {
        return sizeof(DmaArbiter);
    }

private:
/// Слот очереди: объект завершения живёт здесь и не может «повиснуть» на стеке.
    struct Slot {
        State              state = State::Free;
        DmaJob             job{};
        async::completion  done{};
        DmaChannel         tx_ch{};
        DmaChannel         rx_ch{};
        Status             result = Status::Busy;
        Size               transferred = 0u;
        uint32_t           order = 0u;      ///< порядок приёма (FIFO)
        uint32_t           queued_ms = 0u;  ///< когда приняли (для замера ожидания)
        uint32_t           wait_ms = 0u;    ///< сколько ждал канал
        bool               started = false;
        uint16_t           seq = 0u;        ///< поколение слота
    };

    DmaArbiter() noexcept = default;

    DmaArbiter(const DmaArbiter&)            = delete;
    DmaArbiter& operator=(const DmaArbiter&) = delete;

    Status submitLocked(const DmaJob& job, uint32_t timeout_ms, DmaTicket& out) noexcept;

/// Раздать каналы: запустить готовые работы. Вызывается при приёме и завершении.
    void dispatchLocked() noexcept;
    bool startNextLocked() noexcept;
    bool startSlotLocked(Slot& s) noexcept;

    bool channelsFree(const DmaJob& job) const noexcept;
    bool acquireChannels(Slot& s) noexcept;
    void releaseChannels(Slot& s) noexcept;
    bool ownerBusy(const void* owner) const noexcept;

    /// Завершение работы (колбэк объекта завершения слота).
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
