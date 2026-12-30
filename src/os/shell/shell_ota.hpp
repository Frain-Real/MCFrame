// Опциональные команды OTA: состояние сессии и счётчики приёма.
#pragma once

#include "shell.hpp"
#include "../ota/ota.hpp"

namespace embed::shell {

namespace ota_shell_detail {

inline bool word_is(const char* p, const char* word, Size len) noexcept {
    for (Size i = 0u; i < len; ++i) {
        if (p[i] != word[i]) return false;
    }
    const char next = p[len];
    return next == '\0' || next == ' ' || next == '\t';
}

inline const char* skip_spaces(const char* p) noexcept {
    while (*p == ' ' || *p == '\t') ++p;
    return p;
}

inline bool only_yes_remains(const char* p) noexcept {
    p = skip_spaces(p);
    if (*p == '\0') return true;
    if (!word_is(p, "--yes", 5u)) return false;
    p = skip_spaces(p + 5);
    return *p == '\0';
}

inline void write_status(Console& c, ota::Service& svc) noexcept {
    const ota::Stats st = svc.stats();
    const ota::Config& cfg = svc.config();
    c.write("state=");
    c.write(ota::proto::state_text(svc.state()));
    c.write(" [code ");
    c.write_u32(static_cast<uint32_t>(svc.state()));
    c.write("]");
    c.write(" session=");
    c.write(svc.session_active() ? "yes" : "no");
    c.write(" slot=");
    c.write_u32(svc.session_slot());
    c.write(" offset=");
    c.write_u32(svc.next_offset());
    c.write("\n");

    c.write("ota: boot_slot=");
    if (cfg.active_slot == ota::kSlotNone) {
        c.write("unknown");
    } else {
        c.write_u32(cfg.active_slot);
    }
    c.write(" running_fw_version=");
    c.write_u32(cfg.fw_version);
    c.write(" signature=");
    if (cfg.require_signature) {
        c.write("required");
    } else if (cfg.verify_signature != nullptr) {
        c.write("enabled");
    } else {
        c.write("disabled");
    }
    c.write("\n");

    for (uint8_t slot = 0u; slot < 2u; ++slot) {
        ota::SlotRecord rec{};
        const Status rs = svc.slot_record(slot, rec);
        c.write("ota: slot ");
        c.write_u32(slot);
        c.write(": ");
        if (rs == Status::NotFound) {
            c.write("no record\n");
        } else if (rs != Status::Ok) {
            c.write("unavailable: ");
            c.write(status_text(rs));
            c.write(" [code ");
            c.write_u32(static_cast<uint32_t>(rs));
            c.write("]\n");
        } else {
            c.write("state=");
            c.write(ota::proto::state_text(static_cast<ota::proto::State>(rec.state)));
            c.write(" fw=");
            c.write_u32(rec.fw_version);
            c.write(" size=");
            c.write_u32(rec.image_size);
            c.write(" verified=");
            c.write(rec.verified() ? "yes" : "no");
            c.write(" signed=");
            c.write((rec.flags & ota::kRecFlagSignOk) != 0u ? "yes" : "no");
            c.write(" boot_attempts=");
            c.write_u32(rec.boot_attempts);
            c.write("\n");
        }
    }

    c.write("ota: stats frames=");
    c.write_u32(st.frames);
    c.write(" bad=");
    c.write_u32(st.bad_frames);
    c.write(" bytes=");
    c.write_u32(st.bytes_written);
    c.write(" verify_ok=");
    c.write_u32(st.verify_ok);
    c.write(" verify_fail=");
    c.write_u32(st.verify_fail);
    c.write(" signature_ok=");
    c.write_u32(st.signature_ok);
    c.write(" signature_fail=");
    c.write_u32(st.signature_fail);
    c.write(" activations=");
    c.write_u32(st.activations);
    c.write(" rollbacks=");
    c.write_u32(st.rollbacks);
    c.write("\n");
}

} // namespace ota_shell_detail

inline void cmd_ota(Console& c, const char* args) noexcept {
    auto& svc = ota::Service::instance();
    const char* p = ota_shell_detail::skip_spaces(args != nullptr ? args : "");

    if (ota_shell_detail::word_is(p, "status", 6u)) {
        p = ota_shell_detail::skip_spaces(p + 6u);
        if (*p != '\0') {
            c.write("usage: ota status\n");
            return;
        }
    }

    if (*p == '\0') {
        if (!svc.initialized()) {
            c.write("ota: not initialized (call ota::Service::init first)\n");
            return;
        }
        ota_shell_detail::write_status(c, svc);
        return;
    }

    if (ota_shell_detail::word_is(p, "activate", 8u)) {
        if (c.restricted()) {
            c.write("denied: dangerous command disabled: ota activate\n");
            return;
        }
        if (!has_confirmation_flag(args)) {
            c.write("dangerous command requires --yes: ota activate <slot> --yes\n");
            return;
        }
        p = ota_shell_detail::skip_spaces(p + 8);
        if ((*p != '0' && *p != '1') ||
            (p[1] != '\0' && p[1] != ' ' && p[1] != '\t')) {
            c.write("usage: ota activate <0|1> --yes\n");
            return;
        }
        const uint8_t slot = static_cast<uint8_t>(*p - '0');
        if (!ota_shell_detail::only_yes_remains(p + 1)) {
            c.write("usage: ota activate <0|1> --yes\n");
            return;
        }
        if (!svc.initialized()) {
            c.write("ota: not initialized\n");
            return;
        }
        {
            ota::SlotRecord rec{};
            const Status rs = svc.slot_record(slot, rec);
            c.write("ota: target slot ");
            c.write_u32(slot);
            if (rs == Status::Ok) {
                c.write(": fw=");
                c.write_u32(rec.fw_version);
                c.write(" size=");
                c.write_u32(rec.image_size);
                c.write(" state=");
                c.write(ota::proto::state_text(
                    static_cast<ota::proto::State>(rec.state)));
                c.write(" boot_attempts=");
                c.write_u32(rec.boot_attempts);
            } else {
                c.write(": no image record");
            }
            c.write("\n");
        }
        c.write("ota: activate makes slot ");
        c.write_u32(slot);
        c.write(" the boot target after reboot; if it fails to confirm, "
                "the bootloader rolls back\n");
        const Status st = svc.activate(slot);
        if (st == Status::Ok) {
            c.write("ota: slot ");
            c.write_u32(slot);
            c.write(" activated; reboot to apply\n");
        } else if (st == Status::AlreadyExists) {
            c.write("ota: slot ");
            c.write_u32(slot);
            c.write(" is already active or pending\n");
        } else if (st == Status::NotSupported) {
            c.write("ota: slot is not verified; upload and verify image first\n");
        } else if (st == Status::PermissionDenied) {
            c.write("ota: slot rejected by signature policy\n");
        } else if (st == Status::NotFound) {
            c.write("ota: slot has no image record\n");
        } else {
            c.write("ota: activate failed: ");
            c.write(status_text(st));
            c.write(" [code ");
            c.write_u32(static_cast<uint32_t>(st));
            c.write("]");
            c.write("\n");
        }
        return;
    }

    if (ota_shell_detail::word_is(p, "rollback", 8u)) {
        if (c.restricted()) {
            c.write("denied: dangerous command disabled: ota rollback\n");
            return;
        }
        if (!has_confirmation_flag(args)) {
            c.write("dangerous command requires --yes: ota rollback --yes\n");
            return;
        }
        if (!ota_shell_detail::only_yes_remains(p + 8)) {
            c.write("usage: ota rollback --yes\n");
            return;
        }
        if (!svc.initialized()) {
            c.write("ota: not initialized\n");
            return;
        }
        {
            const ota::Config& cfg = svc.config();
            c.write("ota: rollback: active slot=");
            if (cfg.active_slot == ota::kSlotNone) {
                c.write("unknown");
            } else {
                c.write_u32(cfg.active_slot);
                ota::SlotRecord rec{};
                if (svc.slot_record(cfg.active_slot, rec) == Status::Ok) {
                    c.write(" fw=");
                    c.write_u32(rec.fw_version);
                    c.write(" boot_attempts=");
                    c.write_u32(rec.boot_attempts);
                }
            }
            c.write("\nota: rollback switches the active slot and requires reboot\n");
        }
        const Status st = svc.rollback();
        if (st == Status::Ok) {
            c.write("ota: rollback scheduled; reboot to apply\n");
        } else if (st == Status::NotFound) {
            c.write("ota: no rollback candidate\n");
        } else {
            c.write("ota: rollback failed: ");
            c.write(status_text(st));
            c.write(" [code ");
            c.write_u32(static_cast<uint32_t>(st));
            c.write("]");
            c.write("\n");
        }
        return;
    }

    c.write("usage: ota [status] | ota activate <0|1> --yes | ota rollback --yes\n");
}

inline void add_ota_commands(Console& c) noexcept {
    static const Command cmds[] = {
        {"ota", "OTA status; ota status | activate <slot> --yes | rollback --yes",
         &cmd_ota, 0u, "status activate rollback"},
    };
    (void)c.add(cmds, 1u);
}

} // namespace embed::shell
