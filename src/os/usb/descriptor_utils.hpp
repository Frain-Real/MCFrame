#pragma once

#include "../common.hpp"

namespace embed::usb::detail {

/// Заменить bEndpointAddress (дескриптор endpoint, тип 5) во всём
/// configuration descriptor. from/to — полный адрес с направлением (0x82 и т.п.).
inline Status remap_endpoint_in_config(uint8_t* config, Size len,
                                       uint8_t from, uint8_t to) noexcept {
    if (config == nullptr || from == 0u || to == 0u) return Status::InvalidArg;
    bool found = false;
    for (Size i = 0u; i < len; ) {
        const uint8_t blen = config[i];
        if (blen < 2u || i + blen > len) return Status::Corruption;
        if (config[i + 1u] == 5u && blen >= 7u && config[i + 2u] == from) {
            config[i + 2u] = to;
            found = true;
        }
        i += blen;
    }
    return found ? Status::Ok : Status::NotFound;
}

/// Смещения и исходные ссылки CDC Call Management (0x24/0x01) и Union
/// (0x24/0x06) внутри configuration descriptor.
struct InterfaceRefs {
    Size call_mgmt_off = 0u;
    uint8_t call_mgmt_rel = 0u;
    Size union_off = 0u;
    uint8_t union_rel0 = 0u;
    uint8_t union_rel1 = 0u;
};

/// Найти ссылки Call Management/Union один раз после копирования дескриптора.
inline InterfaceRefs scan_interface_refs(const uint8_t* config, Size len) noexcept {
    InterfaceRefs refs{};
    if (config == nullptr) return refs;
    for (Size i = 0u; i + 2u <= len; ) {
        const uint8_t blen = config[i];
        if (blen < 2u || i + blen > len) break;
        if (config[i + 1u] == 0x24u && blen >= 5u) {
            if (config[i + 2u] == 0x01u) {
                refs.call_mgmt_off = i;
                refs.call_mgmt_rel = config[i + 4u];
            } else if (config[i + 2u] == 0x06u) {
                refs.union_off = i;
                refs.union_rel0 = config[i + 3u];
                refs.union_rel1 = config[i + 4u];
            }
        }
        i += blen;
    }
    return refs;
}

/// Сдвинуть ссылки на base (composite: номер первого интерфейса функции).
inline void apply_interface_base(uint8_t* config, const InterfaceRefs& refs,
                                 uint8_t base) noexcept {
    if (config == nullptr) return;
    if (refs.call_mgmt_off != 0u) {
        config[refs.call_mgmt_off + 4u] = static_cast<uint8_t>(base + refs.call_mgmt_rel);
    }
    if (refs.union_off != 0u) {
        config[refs.union_off + 3u] = static_cast<uint8_t>(base + refs.union_rel0);
        config[refs.union_off + 4u] = static_cast<uint8_t>(base + refs.union_rel1);
    }
}

} // namespace embed::usb::detail
