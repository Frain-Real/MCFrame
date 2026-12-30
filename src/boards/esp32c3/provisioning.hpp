// Окно BLE-провижининга ESP32-C3.
//
// Провижининг никогда не открыт постоянно: окно открывается явным
// действием (команда консоли или кнопка), ограничено по времени и
// закрывается после первого успешного применения учётных данных.
// Заголовок не зависит от ESP-IDF и тестируется на хосте.
#pragma once

#include "os/common.hpp"

namespace embed::esp32c3 {

class ProvisionWindow {
public:
    enum class CloseReason : uint8_t {
        None = 0,     // окно ещё ни разу не закрывалось
        Applied,      // учётные данные успешно применены
        Expired,      // истёк заданный срок
        Closed,       // закрыто явной командой
    };

    /// Открыть окно на duration_ms. Нулевой или слишком большой срок
    /// отклоняется, чтобы окно нельзя было сделать бесконечным.
    Status open(uint32_t now_ms, uint32_t duration_ms) noexcept {
        if (duration_ms == 0u || duration_ms > kMaxWindowMs) {
            return Status::InvalidArg;
        }
        open_ = true;
        deadline_ms_ = now_ms + duration_ms;
        last_close_ = CloseReason::None;
        return Status::Ok;
    }

    /// Закрыть окно по истечении срока. Возвращает true, если окно
    /// только что закрылось.
    bool expire(uint32_t now_ms) noexcept {
        if (!open_ || !reached(now_ms, deadline_ms_)) return false;
        open_ = false;
        last_close_ = CloseReason::Expired;
        return true;
    }

    /// Открыто ли окно на момент now_ms (истёкшее окно закрывается).
    bool active(uint32_t now_ms) noexcept {
        (void)expire(now_ms);
        return open_;
    }

    /// Закрыть после успешного применения. Возвращает true, если окно
    /// было открыто (значит, состояние BLE/рекламы нужно обновить).
    bool on_applied() noexcept {
        if (!open_) return false;
        open_ = false;
        last_close_ = CloseReason::Applied;
        return true;
    }

    /// Закрыть явной командой. Возвращает true, если окно было открыто.
    bool close() noexcept {
        if (!open_) return false;
        open_ = false;
        last_close_ = CloseReason::Closed;
        return true;
    }

    bool is_open() const noexcept { return open_; }
    CloseReason last_close() const noexcept { return last_close_; }
    /// Остаток окна в миллисекундах (0, если окно закрыто или уже истекло).
    uint32_t remaining_ms(uint32_t now_ms) noexcept {
        if (!open_ || reached(now_ms, deadline_ms_)) return 0u;
        return deadline_ms_ - now_ms;
    }

    static constexpr uint32_t kMaxWindowMs = 600000u; // 10 минут

private:
    // Сравнение с учётом переполнения 32-битного счётчика миллисекунд.
    static bool reached(uint32_t now_ms, uint32_t deadline_ms) noexcept {
        return static_cast<int32_t>(now_ms - deadline_ms) >= 0;
    }

    bool open_ = false;
    uint32_t deadline_ms_ = 0u;
    CloseReason last_close_ = CloseReason::None;
};

} // namespace embed::esp32c3
