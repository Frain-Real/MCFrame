// platforms/stm32g4/usb_fs_g4.hpp
#pragma once
#include "os/usb/usb.hpp"

#if defined(MCFRAME_SOC_STM32G4)

namespace embed::stm32g4::usb {

/// USB 2.0 FS device (не OTG) для STM32G4: EP0 enumeration + EP1..3 bulk
/// (64 байта). Регистры STM32 USB-FS (PMA), опрос из задачи/прерывания
/// приложения.
class UsbFsG4Hal final : public embed::usb::Hal {
public:
    using SetupCallback = void (*)(void* ctx, const embed::usb::Setup& s,
                                   const uint8_t* out, Size out_len) noexcept;
    using OutCallback = void (*)(void* ctx, uint8_t ep,
                                 const uint8_t* data, Size len) noexcept;

    Status init(SetupCallback on_setup, OutCallback on_out, void* ctx) noexcept;
    void poll() noexcept;

    Status ep0_write(const void* data, Size len) noexcept override;
    Status ep0_read(void* data, Size cap, Size& got) noexcept override;
    Status ep_write(uint8_t ep, const void* data, Size len) noexcept override;
    Status ep_read(uint8_t ep, void* data, Size cap, Size& got) noexcept override;
    void stall_ep0() noexcept override;
    Status set_halt(uint8_t ep, bool halt) noexcept override;
    Status set_address(uint8_t address) noexcept override;
    Status suspend() noexcept override;
    Status resume() noexcept override;

private:
    void handle_reset() noexcept;
    void handle_ep0() noexcept;
    void handle_ep(uint8_t ep) noexcept;
    void send_ep0_next() noexcept;
    void push_out(uint8_t ep, const uint8_t* data, Size len) noexcept;
    static constexpr Size kOutRingSize = 256u;

    SetupCallback setup_cb_ = nullptr;
    OutCallback out_cb_ = nullptr;
    void* ctx_ = nullptr;
    bool inited_ = false;
    uint8_t ctrl_out_[4096]{};
    Size ctrl_out_len_ = 0u;
    Size ctrl_pos_ = 0u;
    // Control IN данные копируются: ep0_write асинхронный (продолжение по
    // CTR_TX), а вызывающий код передаёт временные буферы.
    uint8_t ctrl_in_buf_[512]{};
    const uint8_t* ctrl_in_ = nullptr;
    Size ctrl_in_len_ = 0u;
    Size ctrl_in_pos_ = 0u;
    bool ctrl_in_active_ = false;
    embed::usb::Setup pending_setup_{};
    bool expect_out_ = false;
    uint8_t pending_address_ = 0u;
    bool address_pending_ = false;
    // Приёмные кольца bulk OUT EP1..3 (ep_read забирает пакеты, не давая
    // буферу насыщаться на длинных передачах).
    uint8_t out_buf_[3][kOutRingSize]{};
    Size out_head_[3]{};
    Size out_count_[3]{};
};

} // namespace embed::stm32g4::usb

#endif
