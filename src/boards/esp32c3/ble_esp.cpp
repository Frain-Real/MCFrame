#include "boards/esp32c3/ble_esp.hpp"
#include "esp_log.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_sm.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "os/os_mbuf.h"
#include "esp_random.h"
#include <cstring>
#include <cstdint>

namespace embed::esp32c3 {
using hal::BleCapAdv;
using hal::BleCapBroadcast;
using hal::BleCapCentral;
using hal::BleAddr;
using hal::BleCapEvents;
using hal::BleCapGatt;
using hal::BleCapNotify;
using hal::BleCapScan;
using hal::BleScanResult;
namespace {

constexpr char kTag[] = "ble";
BleEsp* g_ble = nullptr;

const ble_uuid128_t kSvcUuid = BLE_UUID128_INIT(
    0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x6d,0x63,0x66,0x72);
const ble_uuid128_t kSsidUuid = BLE_UUID128_INIT(
    0x02,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x6d,0x63,0x66,0x72);
const ble_uuid128_t kPassUuid = BLE_UUID128_INIT(
    0x03,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x6d,0x63,0x66,0x72);
const ble_uuid128_t kCmdUuid = BLE_UUID128_INIT(
    0x04,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x6d,0x63,0x66,0x72);
const ble_uuid128_t kStatusUuid = BLE_UUID128_INIT(
    0x05,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x6d,0x63,0x66,0x72);

uint16_t h_ssid = 0u;
uint16_t h_pass = 0u;
uint16_t h_cmd = 0u;
uint16_t h_status = 0u;

void copy_str(char* dst, Size cap, const char* src) noexcept {
    if (dst == nullptr || cap == 0u) return;
    Size i = 0u;
    if (src != nullptr) while (src[i] != '\0' && i + 1u < cap) { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

} // namespace

Status BleEsp::init(const BleConfig& cfg) noexcept {
    if (inited_) return Status::AlreadyExists;
    copy_str(name_, sizeof(name_), cfg.name != nullptr ? cfg.name : "MCFrame");
    copy_str(prov_status_, sizeof(prov_status_), "ok");
    g_ble = this;

    if (nimble_port_init() != ESP_OK) return Status::HardwareError;
    security_ = cfg.security;
    auto_advertise_ = cfg.auto_advertise;
    passkey_ = cfg.passkey;
    prov_enabled_ = false;
    ble_hs_cfg.sync_cb = &BleEsp::on_sync;
    ble_hs_cfg.sm_io_cap = (cfg.security == hal::BleSecurity::Mitm)
        ? BLE_SM_IO_CAP_DISP_ONLY : BLE_SM_IO_CAP_NO_IO;
    ble_hs_cfg.sm_sc = (cfg.security != hal::BleSecurity::None) ? 1 : 0;
    ble_hs_cfg.sm_mitm = (cfg.security == hal::BleSecurity::Mitm) ? 1 : 0;
    ble_hs_cfg.sm_bonding = cfg.bonding ? 1 : 0;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_svc_gap_init();
    ble_svc_gatt_init();

    // Флаги характеристик должны соответствовать запрошенному уровню
    // безопасности: при BleSecurity::None требование ENC/AUTHEN сделало бы
    // запись невозможной (pairing не запускается), а при Mitm — пропустило бы
    // неаутентифицированного клиента.
    ble_gatt_chr_flags write_flags = BLE_GATT_CHR_F_WRITE;
    ble_gatt_chr_flags status_flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY;
    if (cfg.security == hal::BleSecurity::JustWorks) {
        write_flags |= BLE_GATT_CHR_F_WRITE_ENC;
        status_flags |= BLE_GATT_CHR_F_READ_ENC;
    } else if (cfg.security == hal::BleSecurity::Mitm) {
        write_flags |= BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN;
        status_flags |= BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_READ_AUTHEN;
    }
    static struct ble_gatt_chr_def chars[5]{};
    chars[0].uuid = &kSsidUuid.u;   chars[0].access_cb = &BleEsp::gatt_access;
    chars[0].arg = reinterpret_cast<void*>(1); chars[0].flags = write_flags;
    chars[0].val_handle = &h_ssid;
    chars[1].uuid = &kPassUuid.u;   chars[1].access_cb = &BleEsp::gatt_access;
    chars[1].arg = reinterpret_cast<void*>(2); chars[1].flags = write_flags;
    chars[1].val_handle = &h_pass;
    chars[2].uuid = &kCmdUuid.u;    chars[2].access_cb = &BleEsp::gatt_access;
    chars[2].arg = reinterpret_cast<void*>(3); chars[2].flags = write_flags;
    chars[2].val_handle = &h_cmd;
    chars[3].uuid = &kStatusUuid.u; chars[3].access_cb = &BleEsp::gatt_access;
    chars[3].arg = reinterpret_cast<void*>(4);
    chars[3].flags = status_flags;
    chars[3].val_handle = &h_status;
    static struct ble_gatt_svc_def svcs[2]{};
    svcs[0].type = BLE_GATT_SVC_TYPE_PRIMARY;
    svcs[0].uuid = &kSvcUuid.u;
    svcs[0].characteristics = chars;
    if (ble_gatts_count_cfg(svcs) != 0) {
        (void)nimble_port_deinit();
        return Status::HardwareError;
    }
    if (ble_gatts_add_svcs(svcs) != 0) {
        (void)nimble_port_deinit();
        return Status::HardwareError;
    }

    queue_ = xQueueCreateStatic(8u, sizeof(BleEvent), reinterpret_cast<uint8_t*>(queue_buf_),
                                &queue_storage_);
    if (queue_ == nullptr) {
        (void)nimble_port_deinit();
        return Status::NoMemory;
    }
    task_ = xTaskCreateStatic(&BleEsp::dispatch_task, "ble-ev", 4096u, this, 9u,
                              task_stack_, &task_storage_);
    if (task_ == nullptr) {
        queue_ = nullptr;
        (void)nimble_port_deinit();
        return Status::NoMemory;
    }

    // Хост-задача может сразу вызвать on_sync(), поэтому inited_ должен быть
    // выставлен до её запуска.
    inited_ = true;
    nimble_port_freertos_init(&BleEsp::host_task);
    return Status::Ok;
}

void BleEsp::host_task(void*) {
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void BleEsp::on_sync() {
    if (g_ble == nullptr) return;
    (void)ble_svc_gap_device_name_set(g_ble->name_);
    if (g_ble->auto_advertise_ && g_ble->role_ == BleRole::Peripheral) {
        (void)g_ble->advertise(BleAdvData{});
    }
}

Status BleEsp::set_role(BleRole role) noexcept {
    if (!inited_) return Status::Unavailable;
    role_ = role;
    if (role == BleRole::Central) {
        (void)stop_advertise();
        (void)scan_stop();
        return Status::Ok;
    }
    if (role == BleRole::Observer) {
        (void)stop_advertise();
        return scan_start(scan_cb_, scan_ctx_);
    }
    (void)scan_stop();
    return advertise(BleAdvData{});
}

Status BleEsp::advertise(const BleAdvData&) noexcept {
    if (!inited_) return Status::Unavailable;
    struct ble_hs_adv_fields fields{};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name = reinterpret_cast<const uint8_t*>(name_);
    fields.name_len = static_cast<uint8_t>(std::strlen(name_));
    fields.name_is_complete = 1;
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) return Status::HardwareError;

    struct ble_gap_adv_params params{};
    params.conn_mode = (role_ == BleRole::Broadcaster)
        ? BLE_GAP_CONN_MODE_NON : BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    rc = ble_gap_adv_start(BLE_OWN_ADDR_PUBLIC, nullptr, BLE_HS_FOREVER,
                           &params, &BleEsp::gap_event, this);
    if (rc != 0 && rc != BLE_HS_EALREADY) return Status::HardwareError;
    advertising_ = true;
    return Status::Ok;
}

Status BleEsp::stop_advertise() noexcept {
    if (!inited_) return Status::Unavailable;
    (void)ble_gap_adv_stop();
    advertising_ = false;
    return Status::Ok;
}

Status BleEsp::set_provisioning(bool enabled) noexcept {
    if (!inited_) return Status::Unavailable;
    if (!enabled) {
        prov_enabled_ = false;
        (void)stop_advertise();
        if (std::strcmp(prov_status_, "open") == 0) {
            copy_str(prov_status_, sizeof(prov_status_), "closed");
        }
        return Status::Ok;
    }
    prov_enabled_ = true;
    copy_str(prov_status_, sizeof(prov_status_), "open");
    if (role_ == BleRole::Peripheral || role_ == BleRole::Broadcaster) {
        return advertise(BleAdvData{});
    }
    return Status::Ok;
}

bool BleEsp::provisioning_enabled() const noexcept {
    return prov_enabled_ != false;
}

Status BleEsp::add_service(const BleUuid&) noexcept { return inited_ ? Status::Ok : Status::Unavailable; }

Status BleEsp::add_gatt_service(const BleGattService& svc) noexcept {
    if (!inited_) return Status::Unavailable;
    if (custom_count_ >= kMaxCustomServices || svc.count == 0u || svc.count > 4u) {
        return Status::NoMemory;
    }
    CustomService& cs = custom_[custom_count_];
    if (ble_uuid_init_from_buf(&cs.uuid, svc.uuid.bytes, sizeof(svc.uuid.bytes)) != 0) {
        return Status::InvalidArg;
    }
    for (uint8_t i = 0u; i < svc.count; ++i) {
        CustomChar& cc = cs.chars[i];
        if (ble_uuid_init_from_buf(&cc.uuid, svc.chars[i].uuid.bytes,
                                   sizeof(svc.chars[i].uuid.bytes)) != 0) {
            return Status::InvalidArg;
        }
        cc.len = svc.chars[i].value_len;
        if (cc.len > sizeof(cc.value)) cc.len = sizeof(cc.value);
        for (uint8_t k = 0u; k < cc.len; ++k) cc.value[k] = svc.chars[i].value[k];
        ble_gatt_chr_def& d = cs.defs[i];
        d.uuid = &cc.uuid.u;
        d.access_cb = &BleEsp::custom_access;
        d.arg = &cc;
        d.val_handle = &cc.handle;
        d.flags = 0u;
        if ((svc.chars[i].properties & 0x01u) != 0u) d.flags |= BLE_GATT_CHR_F_READ;
        if ((svc.chars[i].properties & 0x02u) != 0u) d.flags |= BLE_GATT_CHR_F_WRITE;
        if ((svc.chars[i].properties & 0x04u) != 0u) d.flags |= BLE_GATT_CHR_F_NOTIFY;
        if (d.flags == 0u) d.flags = BLE_GATT_CHR_F_READ;
    }
    cs.svc[0].type = BLE_GATT_SVC_TYPE_PRIMARY;
    cs.svc[0].uuid = &cs.uuid.u;
    cs.svc[0].characteristics = cs.defs;
    if (ble_gatts_count_cfg(cs.svc) != 0 ||
        ble_gatts_add_svcs(cs.svc) != 0) {
        return Status::HardwareError;
    }
    cs.used = true;
    ++custom_count_;
    return Status::Ok;
}

Status BleEsp::set_value(uint16_t handle, const void* data, Size len) noexcept {
    if (data == nullptr || len > 32u) return Status::InvalidArg;
    for (uint8_t s = 0u; s < custom_count_; ++s) {
        for (uint8_t i = 0u; i < 4u; ++i) {
            CustomChar& c = custom_[s].chars[i];
            if (c.handle == handle) {
                c.len = static_cast<uint8_t>(len);
                const auto* p = static_cast<const uint8_t*>(data);
                for (Size k = 0u; k < len; ++k) c.value[k] = p[k];
                return Status::Ok;
            }
        }
    }
    return Status::NotFound;
}

int BleEsp::custom_access(uint16_t conn, uint16_t, ::ble_gatt_access_ctxt* ctxt,
                          void* arg) {
    auto* c = static_cast<CustomChar*>(arg);
    auto* self = g_ble;
    if (c == nullptr || ctxt == nullptr) return BLE_ATT_ERR_UNLIKELY;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        return os_mbuf_append(ctxt->om, c->value, c->len) == 0
            ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        const uint16_t n = OS_MBUF_PKTLEN(ctxt->om);
        const uint16_t m = n > sizeof(c->value) ? sizeof(c->value) : n;
        if (os_mbuf_copydata(ctxt->om, 0, m, c->value) != 0) return BLE_ATT_ERR_UNLIKELY;
        c->len = static_cast<uint8_t>(m);
        if (self != nullptr && self->write_cb_ != nullptr) {
            self->write_cb_(self->write_ctx_, c->handle, c->value, m);
        }
        return 0;
    }
    (void)conn;
    return BLE_ATT_ERR_UNLIKELY;
}

Status BleEsp::notify(uint16_t conn, uint16_t attr, const void* data, Size len) noexcept {
    if (!inited_ || data == nullptr) return Status::InvalidArg;
    struct os_mbuf* om = ble_hs_mbuf_from_flat(data, static_cast<uint16_t>(len));
    if (om == nullptr) return Status::NoMemory;
    const int rc = ble_gatts_notify_custom(conn, attr, om);
    if (rc != 0) return Status::HardwareError;
    BleEvent e{BleEvent::Kind::NotificationSent, conn, 0};
    post(e);
    return Status::Ok;
}

Status BleEsp::subscribe(BleEventCallback cb, void* ctx) noexcept {
    cb_ = cb; cb_ctx_ = ctx; return Status::Ok;
}
Status BleEsp::connect(const BleAddr& addr) noexcept {
    if (!inited_) return Status::Unavailable;
    ble_addr_t peer{};
    peer.type = BLE_ADDR_PUBLIC;
    std::memcpy(peer.val, addr.bytes, 6);
    struct ble_gap_conn_params params{};
    params.itvl_min = BLE_GAP_INITIAL_CONN_ITVL_MIN;
    params.itvl_max = BLE_GAP_INITIAL_CONN_ITVL_MAX;
    params.latency = 0;
    params.supervision_timeout = 0x0100;
    params.min_ce_len = 0;
    params.max_ce_len = 0;
    role_ = BleRole::Central;
    const int rc = ble_gap_connect(BLE_OWN_ADDR_PUBLIC, &peer, 10000, &params,
                                   &BleEsp::gap_event, this);
    return rc == 0 ? Status::Ok : Status::HardwareError;
}
Status BleEsp::disconnect(uint16_t conn) noexcept {
    if (!inited_) return Status::Unavailable;
    return ble_gap_terminate(conn != 0u ? conn : conn_, BLE_ERR_REM_USER_CONN_TERM) == 0
        ? Status::Ok : Status::HardwareError;
}

Status BleEsp::on_write(BleWriteCallback cb, void* ctx) noexcept {
    write_cb_ = cb; write_ctx_ = ctx; return Status::Ok;
}

Status BleEsp::scan_start(BleScanCallback cb, void* ctx) noexcept {
    if (!inited_) return Status::Unavailable;
    scan_cb_ = cb; scan_ctx_ = ctx;
    struct ble_gap_disc_params params{};
    params.passive = 0;
    params.filter_duplicates = 1;
    const int rc = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, BLE_HS_FOREVER, &params,
                                &BleEsp::gap_event, this);
    return (rc == 0 || rc == BLE_HS_EALREADY) ? Status::Ok : Status::HardwareError;
}
Status BleEsp::scan_stop() noexcept {
    if (!inited_) return Status::Unavailable;
    (void)ble_gap_disc_cancel();
    return Status::Ok;
}
uint32_t BleEsp::caps() const noexcept {
    return BleCapAdv | BleCapGatt | BleCapNotify | BleCapEvents |
           BleCapScan | BleCapBroadcast | BleCapCentral;
}

void BleEsp::set_provisioning_status(const char* text) noexcept {
    copy_str(prov_status_, sizeof(prov_status_), text != nullptr ? text : "");
}

void ble_provisioning_status(const char* text) noexcept {
    if (g_ble != nullptr) g_ble->set_provisioning_status(text);
}

void BleEsp::post(const BleEvent& e) noexcept {
    if (queue_ != nullptr) (void)xQueueSend(queue_, &e, 0u);
}
void BleEsp::dispatch_task(void* arg) {
    auto* self = static_cast<BleEsp*>(arg);
    BleEvent e{};
    for (;;) {
        if (xQueueReceive(self->queue_, &e, portMAX_DELAY) == pdTRUE) {
            if (self->cb_ != nullptr) self->cb_(self->cb_ctx_, e);
        }
    }
}

int BleEsp::gatt_access(uint16_t conn, uint16_t, ::ble_gatt_access_ctxt* ctxt,
                        void* arg) {
    auto* self = g_ble;
    const int id = static_cast<int>(reinterpret_cast<intptr_t>(arg));
    if (self == nullptr || ctxt == nullptr) return BLE_ATT_ERR_UNLIKELY;
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        if (id >= 1 && id <= 3 && !self->prov_enabled_) {
            self->set_provisioning_status("err: closed");
            return BLE_ATT_ERR_INSUFFICIENT_AUTHOR;
        }
        const uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
        if (len > 64u) {
            self->set_provisioning_status("err: too long");
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        if (id == 1 && (len == 0u || len > 32u)) {
            self->set_provisioning_status("err: ssid len");
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        if (id == 2 && (len == 0u || len > 64u)) {
            self->set_provisioning_status("err: pass len");
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        char tmp[65]{};
        if (os_mbuf_copydata(ctxt->om, 0, len, tmp) != 0) return BLE_ATT_ERR_UNLIKELY;
        tmp[len] = '\0';
        if (id == 1) { std::memcpy(self->ssid_, tmp, len); self->ssid_[len] = '\0'; }
        else if (id == 2) { std::memcpy(self->pass_, tmp, len); self->pass_[len] = '\0'; }
        if (self->write_cb_ != nullptr) self->write_cb_(self->write_ctx_, id, tmp, len);
        return 0;
    }
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR && id == 4) {
        const char* status = self->prov_status_[0] != '\0' ? self->prov_status_ : "ok";
        return os_mbuf_append(ctxt->om, status, static_cast<uint16_t>(std::strlen(status))) == 0
            ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    (void)conn;
    return BLE_ATT_ERR_UNLIKELY;
}

int BleEsp::gap_event(::ble_gap_event* event, void* arg) {
    auto* self = static_cast<BleEsp*>(arg);
    if (self == nullptr) return 0;
    switch (event->type) {
        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status == 0) {
                self->conn_ = event->connect.conn_handle;
                BleEvent e{BleEvent::Kind::Connected, self->conn_, 0};
                self->post(e);
            }
            break;
        case BLE_GAP_EVENT_DISCONNECT: {
            self->conn_ = 0u;
            BleEvent e{BleEvent::Kind::Disconnected, event->disconnect.conn.conn_handle, 0};
            self->post(e);
            break;
        }
        case BLE_GAP_EVENT_ADV_COMPLETE:
            self->advertising_ = false;
            break;
        case BLE_GAP_EVENT_ENC_CHANGE: {
            BleEvent e{BleEvent::Kind::Secured,
                       event->enc_change.conn_handle,
                       event->enc_change.status};
            self->post(e);
            break;
        }
        case BLE_GAP_EVENT_PASSKEY_ACTION: {
            // Mitm: C3 выводит passkey, ввод — на стороне клиента.
            if (event->passkey.params.action == BLE_SM_IOACT_DISP) {
                uint32_t key = self->passkey_;
                if (key == 0u || key > 999999u) {
                    key = 100000u + (esp_random() % 900000u);
                }
                struct ble_sm_io io{};
                io.action = BLE_SM_IOACT_DISP;
                io.passkey = key;
                self->post(BleEvent{BleEvent::Kind::Passkey,
                                   event->passkey.conn_handle,
                                   static_cast<int32_t>(key)});
                (void)ble_sm_inject_io(event->passkey.conn_handle, &io);
            }
            break;
        }
        case BLE_GAP_EVENT_NOTIFY_RX: {
            if (self->notify_cb_ != nullptr && event->notify_rx.om != nullptr) {
                uint8_t buf[128]{};
                const uint16_t n = OS_MBUF_PKTLEN(event->notify_rx.om);
                const uint16_t m = n > sizeof(buf) ? sizeof(buf) : n;
                if (os_mbuf_copydata(event->notify_rx.om, 0, m, buf) == 0) {
                    self->notify_cb_(self->notify_ctx_, event->notify_rx.attr_handle, buf, m);
                }
            }
            break;
        }
        case BLE_GAP_EVENT_DISC: {
            BleScanResult r{};
            std::memcpy(r.addr.bytes, event->disc.addr.val, 6);
            r.rssi = event->disc.rssi;
            const uint8_t* d = event->disc.data;
            const uint8_t n = event->disc.length_data;
            uint8_t i = 0u;
            while (i + 1u < n) {
                const uint8_t len = d[i];
                if (len == 0u || i + len >= n) break;
                const uint8_t type = d[i + 1u];
                if ((type == 0x08u || type == 0x09u) && len > 1u) {
                    const uint8_t sl = (len - 1u < sizeof(r.name) - 1u) ? len - 1u : sizeof(r.name) - 1u;
                    std::memcpy(r.name, &d[i + 2u], sl);
                    r.name[sl] = '\0';
                }
                i = static_cast<uint8_t>(i + len + 1u);
            }
            if (self->scan_cb_ != nullptr) self->scan_cb_(self->scan_ctx_, r);
            break;
        }
        default: break;
    }
    return 0;
}


Status BleEsp::discover_services(uint16_t conn, BleGattServiceCallback cb,
                                 void* ctx) noexcept {
    if (!inited_ || cb == nullptr) return Status::Unavailable;
    svc_cb_ = cb;
    svc_ctx_ = ctx;
    const int rc = ble_gattc_disc_all_svcs(conn, &BleEsp::svc_disc_cb, this);
    return rc == 0 ? Status::Ok : Status::HardwareError;
}

Status BleEsp::discover_chars(uint16_t conn, uint16_t start_handle,
                              uint16_t end_handle, BleGattCharCallback cb,
                              void* ctx) noexcept {
    if (!inited_ || cb == nullptr) return Status::Unavailable;
    chr_cb_ = cb;
    chr_ctx_ = ctx;
    const int rc = ble_gattc_disc_all_chrs(conn, start_handle, end_handle,
                                           &BleEsp::chr_disc_cb, this);
    return rc == 0 ? Status::Ok : Status::HardwareError;
}

Status BleEsp::subscribe_notify(uint16_t conn, uint16_t char_handle, bool enable,
                                BleGattNotifyCallback cb, void* ctx) noexcept {
    if (!inited_ || cb == nullptr) return Status::Unavailable;
    notify_cb_ = cb;
    notify_ctx_ = ctx;
    cccd_enable_ = enable;
    cccd_handle_ = 0u;
    // CCCD — дескриптор сразу после value handle характеристики.
    const int rc = ble_gattc_disc_all_dscs(conn, char_handle, static_cast<uint16_t>(char_handle + 2u),
                                           &BleEsp::dsc_disc_cb, this);
    return rc == 0 ? Status::Ok : Status::HardwareError;
}

Status BleEsp::read_char(uint16_t conn, uint16_t handle,
                         BleGattReadCallback cb, void* ctx) noexcept {
    if (!inited_ || cb == nullptr) return Status::Unavailable;
    read_cb_ = cb;
    read_ctx_ = ctx;
    const int rc = ble_gattc_read(conn, handle, &BleEsp::read_cb, this);
    return rc == 0 ? Status::Ok : Status::HardwareError;
}

Status BleEsp::write_char(uint16_t conn, uint16_t handle, const void* data, Size len,
                          bool with_response, BleGattWriteCallback cb, void* ctx) noexcept {
    if (!inited_ || data == nullptr || len > 65535u) return Status::InvalidArg;
    gatt_write_cb_ = cb;
    gatt_write_ctx_ = ctx;
    const int rc = with_response
        ? ble_gattc_write_flat(conn, handle, data, static_cast<uint16_t>(len),
                               &BleEsp::write_cb, this)
        : ble_gattc_write_no_rsp_flat(conn, handle, data, static_cast<uint16_t>(len));
    return rc == 0 ? Status::Ok : Status::HardwareError;
}

int BleEsp::svc_disc_cb(uint16_t, const struct ble_gatt_error* err,
                        const struct ble_gatt_svc* svc, void* arg) {
    auto* self = static_cast<BleEsp*>(arg);
    if (self == nullptr) return 0;
    if (err != nullptr && err->status == BLE_HS_EDONE) {
        self->svc_cb_ = nullptr;
        return 0;
    }
    if (err == nullptr || err->status != 0 || svc == nullptr) return 0;
    BleGattService out{};
    out.start_handle = svc->start_handle;
    out.end_handle = svc->end_handle;
    if (svc->uuid.u.type == BLE_UUID_TYPE_16) {
        out.uuid.bytes[0] = static_cast<uint8_t>(svc->uuid.u16.value);
        out.uuid.bytes[1] = static_cast<uint8_t>(svc->uuid.u16.value >> 8);
    }
    if (self->svc_cb_ != nullptr) self->svc_cb_(self->svc_ctx_, out);
    return 0;
}

int BleEsp::chr_disc_cb(uint16_t, const struct ble_gatt_error* err,
                        const struct ble_gatt_chr* chr, void* arg) {
    auto* self = static_cast<BleEsp*>(arg);
    if (self == nullptr || self->chr_cb_ == nullptr) return 0;
    if (err != nullptr && err->status == BLE_HS_EDONE) {
        self->chr_cb_ = nullptr;
        return 0;
    }
    if (err != nullptr && err->status != 0) return 0;
    if (chr == nullptr) return 0;
    BleGattChar out{};
    out.handle = chr->val_handle;
    out.properties = static_cast<uint8_t>(chr->properties & 0x1Fu);
    self->chr_cb_(self->chr_ctx_, out);
    return 0;
}

int BleEsp::dsc_disc_cb(uint16_t conn, const struct ble_gatt_error* err,
                        uint16_t chr_val_handle, const struct ble_gatt_dsc* dsc,
                        void* arg) {
    auto* self = static_cast<BleEsp*>(arg);
    if (self == nullptr) return 0;
    if (err != nullptr && err->status == BLE_HS_EDONE) {
        if (self->cccd_handle_ != 0u) {
            const uint8_t v[2] = {static_cast<uint8_t>(self->cccd_enable_ ? 1u : 0u), 0u};
            (void)ble_gattc_write_flat(conn, self->cccd_handle_, v, 2u, nullptr, nullptr);
        }
        return 0;
    }
    if (err != nullptr && err->status != 0) return 0;
    (void)chr_val_handle;
    if (dsc == nullptr) return 0;
    if (dsc->uuid.u.type == BLE_UUID_TYPE_16 &&
        dsc->uuid.u16.value == 0x2902u) {
        self->cccd_handle_ = dsc->handle;
    }
    return 0;
}

int BleEsp::read_cb(uint16_t, const struct ble_gatt_error* err,
                    struct ble_gatt_attr* attr, void* arg) {
    auto* self = static_cast<BleEsp*>(arg);
    if (self == nullptr || self->read_cb_ == nullptr) return 0;
    if (err != nullptr && err->status != 0) {
        self->read_cb_(self->read_ctx_, attr != nullptr ? attr->handle : 0u,
                       Status::HardwareError, nullptr, 0u);
        return 0;
    }
    if (attr == nullptr || attr->om == nullptr) return 0;
    uint8_t buf[64]{};
    const uint16_t len = OS_MBUF_PKTLEN(attr->om);
    const uint16_t n = len > sizeof(buf) ? sizeof(buf) : len;
    if (os_mbuf_copydata(attr->om, 0, n, buf) != 0) return 0;
    self->read_cb_(self->read_ctx_, attr->handle, Status::Ok, buf, n);
    return 0;
}

int BleEsp::write_cb(uint16_t, const struct ble_gatt_error* err,
                     struct ble_gatt_attr* attr, void* arg) {
    auto* self = static_cast<BleEsp*>(arg);
    if (self == nullptr || self->gatt_write_cb_ == nullptr) return 0;
    self->gatt_write_cb_(self->gatt_write_ctx_, attr != nullptr ? attr->handle : 0u,
                    (err != nullptr && err->status != 0) ? Status::HardwareError
                                                         : Status::Ok);
    return 0;
}

} // namespace embed::esp32c3
