// shell_ota.hpp
// ---------------------------------------------------------------------------
// Опциональные команды OTA: состояние сессии и счётчики приёма.
// ---------------------------------------------------------------------------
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
    c.write("state=");
    c.write_u32(static_cast<uint32_t>(svc.state()));
    c.write(" session=");
    c.write(svc.session_active() ? "yes" : "no");
    c.write(" slot=");
    c.write_u32(svc.session_slot());
    c.write(" offset=");
    c.write_u32(svc.next_offset());
    c.write("\n");

    c.write("frames=");
    c.write_u32(st.frames);
    c.write(" bad=");
    c.write_u32(st.bad_frames);
    c.write(" bytes=");
    c.write_u32(st.bytes_written);
    c.write(" verify_ok=");
    c.write_u32(st.verify_ok);
    c.write(" verify_fail=");
    c.write_u32(st.verify_fail);
    c.write(" activations=");
    c.write_u32(st.activations);
    c.write("\n");
}

} // namespace ota_shell_detail

inline void cmd_ota(Console& c, const char* args) noexcept {
    auto& svc = ota::Service::instance();
    const char* p = ota_shell_detail::skip_spaces(args != nullptr ? args : "");

    if (*p == '\0') {
        if (!svc.initialized()) {
            c.write("ota: not initialized\n");
            return;
        }
        ota_shell_detail::write_status(c, svc);
        return;
    }

    if (ota_shell_detail::word_is(p, "activate", 8u)) {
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
            c.write_u32(static_cast<uint32_t>(st));
            c.write("\n");
        }
        return;
    }

    if (ota_shell_detail::word_is(p, "rollback", 8u)) {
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
        const Status st = svc.rollback();
        if (st == Status::Ok) {
            c.write("ota: rollback scheduled; reboot to apply\n");
        } else if (st == Status::NotFound) {
            c.write("ota: no rollback candidate\n");
        } else {
            c.write("ota: rollback failed: ");
            c.write_u32(static_cast<uint32_t>(st));
            c.write("\n");
        }
        return;
    }

    c.write("usage: ota | ota activate <0|1> --yes | ota rollback --yes\n");
}

inline void add_ota_commands(Console& c) noexcept {
    static const Command cmds[] = {
        {"ota", "OTA state; ota activate <slot> --yes | rollback --yes", &cmd_ota},
    };
    (void)c.add(cmds, 1u);
}

} // namespace embed::shell
