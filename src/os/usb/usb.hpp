#pragma once

#include "../common.hpp"

// ЭКСПЕРИМЕНТАЛЬНО: стек USB (HAL STM32F4/G4 и классы) не подключён ни к одной
// production-плате и проверен только host-тестами с fake-регистрами. Перед
// использованием нужны HIL-проверка на реальном контроллере и интеграция с
// платой (инициализация HAL, маршрутизация OUT/классов, вызов Hal::poll()).
namespace embed::usb {

struct Setup {
    uint8_t  type    = 0u;
    uint8_t  request = 0u;
    uint16_t value   = 0u;
    uint16_t index   = 0u;
    uint16_t length  = 0u;

    bool in() const noexcept { return (type & 0x80u) != 0u; }
    bool standard() const noexcept { return (type & 0x60u) == 0u; }
    bool class_request() const noexcept { return (type & 0x60u) == 0x20u; }
};

enum class Speed : uint8_t { Full = 0u, High = 1u };

struct DeviceDescriptor {
    uint8_t  bLength = 18u;
    uint8_t  bDescriptorType = 1u;
    uint16_t bcdUSB = 0x0200u;
    uint8_t  bDeviceClass = 0u;
    uint8_t  bDeviceSubClass = 0u;
    uint8_t  bDeviceProtocol = 0u;
    uint8_t  bMaxPacketSize0 = 64u;
    uint16_t idVendor = 0x1209u;
    uint16_t idProduct = 0x0001u;
    uint16_t bcdDevice = 0x0100u;
    uint8_t  iManufacturer = 1u;
    uint8_t  iProduct = 2u;
    uint8_t  iSerialNumber = 0u;
    uint8_t  bNumConfigurations = 1u;
};
static_assert(sizeof(DeviceDescriptor) == 18u, "USB device descriptor");

/// Контроллер. Все методы могут вернуть NotSupported, если endpoint нет.
class Hal {
public:
    virtual ~Hal() = default;
    virtual Status ep0_write(const void* data, Size len) noexcept = 0;
    virtual Status ep0_read(void* data, Size cap, Size& got) noexcept = 0;
    virtual Status ep_write(uint8_t ep, const void* data, Size len) noexcept = 0;
    virtual Status ep_read(uint8_t ep, void* data, Size cap, Size& got) noexcept = 0;
    virtual void stall_ep0() noexcept = 0;

    /// SET/CLEAR_FEATURE(ENDPOINT_HALT): перевести endpoint в STALL и обратно.
    /// По умолчанию NotSupported (у программной реализации endpoint'а).
    virtual Status set_halt(uint8_t ep, bool halt) noexcept {
        (void)ep; (void)halt;
        return Status::NotSupported;
    }

    /// Применить адрес после status stage SET_ADDRESS (OTG FS пишет DCFG).
    virtual Status set_address(uint8_t) noexcept { return Status::Ok; }
    /// Скорость шины (для device qualifier / other-speed descriptor).
    virtual Speed speed() const noexcept { return Speed::Full; }
    /// Опционально: suspend/resume контроллера.
    virtual Status suspend() noexcept { return Status::NotSupported; }
    virtual Status resume() noexcept { return Status::NotSupported; }
};

class Device;

/// Класс-функция USB; config_descriptor() — ВЕСЬ configuration descriptor в LE.
class Class {
public:
    virtual ~Class() = default;
    virtual const uint8_t* config_descriptor(Size& len) const noexcept = 0;
    virtual Status init(Device* dev) noexcept { (void)dev; return Status::Ok; }

    /// Class-specific запрос: out/out_len — OUT-стадия, in/in_len — ответ IN-стадии.
    virtual Status control(const Setup& s, const uint8_t* out, Size out_len,
                           const uint8_t*& in, Size& in_len) noexcept = 0;

    virtual void configured() noexcept {}
    virtual void unconfigured() noexcept {}
    virtual void set_interface(uint16_t) noexcept {}
    /// Composite: базовый номер первого интерфейса класса (для ссылок CDC Union).
    virtual void set_interface_base(uint8_t) noexcept {}
    virtual void suspended() noexcept {}
    virtual void resumed() noexcept {}

    /// Переназначить endpoint (composite); обновить descriptor и внутренние ep-поля.
    virtual Status remap_endpoint(uint8_t from, uint8_t to) noexcept {
        (void)from; (void)to;
        return Status::NotSupported;
    }
};

class Device {
public:
    Device() noexcept = default;

    Status init(Hal& hal, Class& cls, const DeviceDescriptor& dd = DeviceDescriptor{}) noexcept {
        hal_ = &hal;
        cls_ = &cls;
        dd_ = dd;
        configured_ = false;
        address_ = 0u;
        for (Size i = 0u; i < kMaxInterfaces; ++i) alt_setting_[i] = 0u;
        const Status st = cls_->init(this);
        if (st != Status::Ok) return st;
        // Composite с IAD (интерфейсы, сгруппированные в одну функцию) требует
        // device class 0xEF/0x02/0x01 (Miscellaneous/Common Class/IAD).
        if (dd_.bDeviceClass == 0u && dd_.bDeviceSubClass == 0u &&
            dd_.bDeviceProtocol == 0u) {
            Size n = 0u;
            const uint8_t* d = cls_->config_descriptor(n);
            bool iad = false;
            for (Size pos = 9u; d != nullptr && pos + 2u <= n; ) {
                const Size len = d[pos];
                if (len < 2u || pos + len > n) break;
                if (d[pos + 1u] == 0x0Bu) { iad = true; break; }
                pos += len;
            }
            if (iad) {
                dd_.bDeviceClass = 0xEFu;
                dd_.bDeviceSubClass = 0x02u;
                dd_.bDeviceProtocol = 0x01u;
            }
        }
        return Status::Ok;
    }

    Hal& hal() noexcept { return *hal_; }
    bool configured() const noexcept { return configured_; }
    bool suspended() const noexcept { return suspended_; }
    uint8_t address() const noexcept { return address_; }

    /// Уведомить о suspend/resume шины; контроллер может уснуть/проснуться.
    Status suspend() noexcept {
        if (hal_ == nullptr || cls_ == nullptr) return Status::Unavailable;
        if (!suspended_) {
            suspended_ = true;
            cls_->suspended();
        }
        const Status st = hal_->suspend();
        return (st == Status::NotSupported) ? Status::Ok : st;
    }
    Status resume() noexcept {
        if (hal_ == nullptr || cls_ == nullptr) return Status::Unavailable;
        if (suspended_) {
            suspended_ = false;
            cls_->resumed();
        }
        const Status st = hal_->resume();
        return (st == Status::NotSupported) ? Status::Ok : st;
    }

    /// Обработать setup-пакет; IN-ответ уже отправлен через Hal::ep0_write.
    Status setup(const Setup& s, const uint8_t* out = nullptr, Size out_len = 0u) noexcept {
        if (hal_ == nullptr || cls_ == nullptr) return Status::Unavailable;

        ctrl_wlength_ = s.length;
        if (s.standard()) {
            const uint8_t recipient = static_cast<uint8_t>(s.type & 0x1Fu);
            const uint8_t in_req = (s.request == 0x00u || s.request == 0x06u ||
                                    s.request == 0x08u || s.request == 0x0Au);
            const uint8_t out_req = (s.request == 0x01u || s.request == 0x03u ||
                                     s.request == 0x05u || s.request == 0x09u ||
                                     s.request == 0x0Bu);
            if ((in_req && !s.in()) || (out_req && s.in())) return Status::InvalidArg;
            switch (s.request) {
                case 0x00:
                    if (recipient > 2u) return Status::InvalidArg;
                    return get_status(s);
                case 0x01:
                    if (recipient != 0u && recipient != 2u) return Status::InvalidArg;
                    return feature(s, false);
                case 0x03:
                    if (recipient != 0u && recipient != 2u) return Status::InvalidArg;
                    return feature(s, true);
                case 0x05: {
                    if (recipient != 0u) return Status::InvalidArg;
                    address_ = static_cast<uint8_t>(s.value & 0x7Fu);
                    const Status st = status_ok();
                    if (st == Status::Ok) {
                        const Status a = hal_->set_address(address_);
                        if (a != Status::Ok) return a;
                    }
                    return st;
                }
                case 0x06:
                    if (recipient != 0u) return Status::InvalidArg;
                    return get_descriptor(s);
                case 0x08:
                    if (recipient != 0u) return Status::InvalidArg;
                    return get_configuration();
                case 0x09: {
                    if (recipient != 0u || s.value > 1u) return Status::InvalidArg;
                    for (Size i = 0u; i < kMaxInterfaces; ++i) alt_setting_[i] = 0u;
                    if (s.value == 0u) {
                        if (configured_) cls_->unconfigured();
                        configured_ = false;
                    } else {
                        configured_ = true;
                        cls_->configured();
                    }
                    return status_ok();
                }
                case 0x0A:
                    if (recipient != 1u) return Status::InvalidArg;
                    return get_interface(s);
                case 0x0B:
                    if (recipient != 1u) return Status::InvalidArg;
                    return set_interface(s);
                default: break;
            }
        }
        if (s.class_request()) {
            const uint8_t* in = nullptr;
            Size in_len = 0u;
            const Status st = cls_->control(s, out, out_len, in, in_len);
            if (st != Status::Ok) return st;
            if (s.in()) {
                if (in != nullptr && in_len > 0u) return ep0_reply(in, in_len);
                return status_ok();
            }
            return status_ok();
        }
        return Status::NotSupported;
    }

    Status ep0_reply(const void* data, Size len) noexcept {
        // IN-стадия не длиннее wLength, иначе ломается следующий setup.
        if (len > ctrl_wlength_) len = ctrl_wlength_;
        last_len_ = (len > sizeof(last_)) ? sizeof(last_) : len;
        for (Size i = 0u; i < last_len_; ++i) last_[i] = static_cast<const uint8_t*>(data)[i];
        last_valid_ = true;
        return hal_->ep0_write(data, len);
    }

    const uint8_t* last_response() const noexcept { return last_valid_ ? last_ : nullptr; }
    Size last_len() const noexcept { return last_len_; }
    void clear_response() noexcept { last_valid_ = false; last_len_ = 0u; }

private:
    Status status_ok() noexcept { return hal_->ep0_write(nullptr, 0u); }

    Status get_status(const Setup& s) noexcept {
        // Для устройства: self-powered=0, remote wakeup — реальное состояние
        // из SET/CLEAR_FEATURE(DEVICE_REMOTE_WAKEUP); для endpoint — HALT.
        uint8_t st[2] = {0u, 0u};
        const uint8_t recipient = static_cast<uint8_t>(s.type & 0x1Fu);
        if (recipient == 0u) {
            st[0] = remote_wakeup_ ? 0x02u : 0u;
        } else if (recipient == 2u) {
            st[0] = halted(s.index) ? 1u : 0u;
        }
        return ep0_reply(st, sizeof(st));
    }

    static Size halt_index(uint16_t ep) noexcept {
        return (static_cast<Size>(ep & 0x80u) ? 16u : 0u) | (ep & 0x0Fu);
    }

    bool halted(uint16_t ep) const noexcept {
        if ((ep & 0x0Fu) == 0u) return false;
        return halted_[halt_index(ep)];
    }

    Status feature(const Setup& s, bool set) noexcept {
        const uint8_t recipient = static_cast<uint8_t>(s.type & 0x1Fu);
        if (recipient == 2u) {
            if (s.value != 0u || (s.index & 0x0Fu) == 0u) return Status::InvalidArg;
            halted_[halt_index(s.index)] = set;
            // Сообщаем HAL, чтобы endpoint реально встал в STALL (а не только
            // флаг в Device); NotSupported допустим для программных HAL.
            const Status hs = hal_->set_halt(static_cast<uint8_t>(s.index & 0xFFu), set);
            if (hs != Status::Ok && hs != Status::NotSupported) return hs;
            return status_ok();
        }
        if (recipient == 0u) {
            if (s.value != 1u) return Status::InvalidArg;   // DEVICE_REMOTE_WAKEUP
            remote_wakeup_ = set;
            return status_ok();
        }
        return Status::InvalidArg;
    }

    // Ищем interface descriptor (type 4) с заданным номером/alt в текущем
    // configuration descriptor (в т.ч. composite после переписывания номеров).
    bool interface_exists(uint16_t iface) const noexcept {
        Size n = 0u;
        const uint8_t* d = (cls_ != nullptr) ? cls_->config_descriptor(n) : nullptr;
        if (d == nullptr || n < 9u) return false;
        Size pos = 9u;
        while (pos + 2u <= n) {
            const Size len = d[pos];
            if (len < 2u || pos + len > n) break;
            if (d[pos + 1u] == 4u && len >= 9u &&
                static_cast<uint16_t>(d[pos + 2u]) == iface) {
                return true;
            }
            pos += len;
        }
        return false;
    }

    bool interface_has_alt(uint16_t iface, uint8_t alt) const noexcept {
        Size n = 0u;
        const uint8_t* d = (cls_ != nullptr) ? cls_->config_descriptor(n) : nullptr;
        if (d == nullptr || n < 9u) return false;
        Size pos = 9u;
        while (pos + 2u <= n) {
            const Size len = d[pos];
            if (len < 2u || pos + len > n) break;
            if (d[pos + 1u] == 4u && len >= 9u &&
                static_cast<uint16_t>(d[pos + 2u]) == iface &&
                d[pos + 3u] == alt) {
                return true;
            }
            pos += len;
        }
        return false;
    }

    Status get_interface(const Setup& s) noexcept {
        if (!interface_exists(s.index)) return Status::InvalidArg;
        uint8_t alt = 0u;
        if (s.index < kMaxInterfaces) alt = alt_setting_[s.index];
        return ep0_reply(&alt, 1u);
    }

    Status set_interface(const Setup& s) noexcept {
        // SET_INTERFACE с несуществующим alt setting/интерфейсом должен
        // завершаться STALL, а не молча менять состояние.
        if (s.value > 0xFFu) return Status::InvalidArg;
        const uint8_t alt = static_cast<uint8_t>(s.value);
        if (!interface_has_alt(s.index, alt)) return Status::InvalidArg;
        if (s.index < kMaxInterfaces) alt_setting_[s.index] = alt;
        cls_->set_interface(s.index);
        return status_ok();
    }

    Status get_descriptor(const Setup& s) noexcept {
        const uint8_t type = static_cast<uint8_t>(s.value >> 8);
        if (type == 1u) {
            return ep0_reply(&dd_, sizeof(dd_));
        }
        if (type == 2u) {
            Size n = 0u;
            const uint8_t* d = cls_->config_descriptor(n);
            return (d == nullptr) ? Status::Unavailable : ep0_reply(d, n);
        }
        if (type == 6u) {                         // DEVICE_QUALIFIER
            if (hal_->speed() != Speed::High) return Status::NotSupported;
            const uint8_t q[10] = {
                10u, 6u, static_cast<uint8_t>(dd_.bcdUSB & 0xFFu),
                static_cast<uint8_t>(dd_.bcdUSB >> 8), dd_.bDeviceClass,
                dd_.bDeviceSubClass, dd_.bDeviceProtocol, 64u,
                dd_.bNumConfigurations, 0u
            };
            return ep0_reply(q, sizeof(q));
        }
        if (type == 7u) {                         // OTHER_SPEED_CONFIGURATION
            if (hal_->speed() != Speed::High) return Status::NotSupported;
            Size n = 0u;
            const uint8_t* d = cls_->config_descriptor(n);
            if (d == nullptr) return Status::Unavailable;
            if (n > sizeof(other_speed_)) return Status::NoMemory;
            for (Size i = 0u; i < n; ++i) other_speed_[i] = d[i];
            // Тот же configuration descriptor, но bDescriptorType = 7
            // (OTHER_SPEED_CONFIGURATION), а не 2 (CONFIGURATION).
            if (n >= 2u) other_speed_[1] = 7u;
            return ep0_reply(other_speed_, n);
        }
        if (type == 3u) {
            static const uint8_t lang[4] = {4u, 3u, 0x09u, 0x04u};
            static const uint8_t manufacturer[] = {
                16u, 3u, 'M',0,'C',0,'F',0,'r',0,'a',0,'m',0,'e',0
            };
            static const uint8_t product[] = {
                24u, 3u, 'M',0,'C',0,'F',0,'r',0,'a',0,'m',0,'e',0,' ',0,
                'U',0,'S',0,'B',0
            };
            static const uint8_t serial[] = {
                10u, 3u, '0',0,'0',0,'0',0,'1',0
            };
            const uint8_t sidx = static_cast<uint8_t>(s.value & 0xFFu);
            if (sidx == 0u) {
                if (s.index != 0u) return Status::InvalidArg;
            } else if (s.index != 0x0409u) {
                return Status::InvalidArg;
            }
            switch (sidx) {
                case 0u: return ep0_reply(lang, sizeof(lang));
                case 1u: return ep0_reply(manufacturer, sizeof(manufacturer));
                case 2u: return ep0_reply(product, sizeof(product));
                case 3u: return ep0_reply(serial, sizeof(serial));
                default: return Status::NotFound;
            }
        }
        return Status::NotSupported;
    }

    Status get_configuration() noexcept {
        const uint8_t cfg = configured_ ? 1u : 0u;
        return ep0_reply(&cfg, 1u);
    }

    Hal*   hal_ = nullptr;
    Class* cls_ = nullptr;
    DeviceDescriptor dd_{};
    bool    configured_ = false;
    bool    suspended_ = false;
    uint8_t address_ = 0u;
    static constexpr Size kMaxInterfaces = 16u;
    uint8_t alt_setting_[kMaxInterfaces]{};
    uint16_t ctrl_wlength_ = 0u;
    bool halted_[32]{};
    bool remote_wakeup_ = false;
    uint8_t last_[256]{};
    uint8_t other_speed_[256]{};
    Size    last_len_ = 0u;
    bool    last_valid_ = false;
};

/// Связка Device + Hal для контроллера с setup-callback (STM32 OTG FS).
class Port {
public:
    Port(Hal& hal, Class& cls, const DeviceDescriptor& dd = DeviceDescriptor{}) noexcept
        : hal_(&hal) {
        (void)device_.init(hal, cls, dd);
    }

    Device& device() noexcept { return device_; }
    Hal& hal() noexcept { return *hal_; }
    Status suspend() noexcept { return device_.suspend(); }
    Status resume() noexcept { return device_.resume(); }

    static void on_setup(void* ctx, const Setup& s,
                         const uint8_t* out, Size out_len) noexcept {
        auto* p = static_cast<Port*>(ctx);
        if (p == nullptr) return;
        if (p->device_.setup(s, out, out_len) != Status::Ok) {
            p->hal_->stall_ep0();
        }
    }

private:
    Hal* hal_ = nullptr;
    Device device_{};
};

} // namespace embed::usb
