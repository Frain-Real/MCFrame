// os/boot/boot_app.cpp
// ---------------------------------------------------------------------------
// Обвязка загрузчика со стороны приложения. См. boot_app.hpp — там про то,
// почему это отдельный модуль, а не часть boot.cpp.
// ---------------------------------------------------------------------------
#include "boot_app.hpp"

namespace embed::boot {

Status fill_ota_config(ota::Config& ota_cfg, const Config& boot_cfg) noexcept {
    if (boot_cfg.storage == nullptr) return Status::InvalidArg;
    if (!boot_cfg.layout.valid()) return Status::InvalidArg;

    ota_cfg.storage          = boot_cfg.storage;
    ota_cfg.meta_offset      = boot_cfg.layout.meta_offset;
    ota_cfg.meta_size        = boot_cfg.layout.meta_size;
    ota_cfg.meta_backup_offset = boot_cfg.layout.meta_backup_offset;
    ota_cfg.meta_backup_size   = boot_cfg.layout.meta_backup_size;
    ota_cfg.slot_offset[0]   = boot_cfg.layout.slot_offset[0];
    ota_cfg.slot_capacity[0] = boot_cfg.layout.slot_size[0];
    ota_cfg.slot_offset[1]   = boot_cfg.layout.slot_offset[1];
    ota_cfg.slot_capacity[1] = boot_cfg.layout.slot_size[1];
    ota_cfg.note_base        = boot_cfg.note_base;
    // Политика signed обязана действовать и на приём: иначе VERIFY/активация
    // могли бы обойти проверку подписи, которую требует загрузчик.
    ota_cfg.require_signature = boot_cfg.require_signature;
    ota_cfg.verify_signature  = boot_cfg.verify_signature;
    ota_cfg.signature_ctx     = boot_cfg.signature_ctx;
    ota_cfg.fw_version        = boot_cfg.fw_version;
    // Предел пробных загрузок обязан быть одним и тем же у загрузчика и у
    // приёмника OTA: иначе boot_check()/confirm_running() считали бы откат по
    // другому числу, чем загрузчик.
    ota_cfg.max_boot_attempts = boot_cfg.max_boot_attempts;

    // Активный слот — тот, из которого СЕЙЧАС исполняется код (VTOR), а не
    // константа сборки: приложение, собранное для слота A и запущенное из слота
    // B, «подтвердило» бы чужую загрузку, и счётчик попыток не сбросился бы.
    const uint8_t slot = Loader::instance().current_slot();
    ota_cfg.active_slot = slot;

    if (slot == Layout::kNoSlot) return Status::NotFound;

    // Приложение обязано работать только с загрузчиком, собранным под ту же
    // раскладку: иначе OTA-метаданные окажутся не там, где их ищет загрузчик
    // (F4: 0x4000 старого загрузчика против 0xC0000 нового), и первый же
    // OTA/откат сломается. Старый загрузчик не несёт метки — отказываем.
    if (!image_layout_matches(*boot_cfg.storage, boot_cfg.layout.boot_offset,
                              boot_cfg.layout.boot_size, boot_cfg.layout)) {
        return Status::NotSupported;
    }
    return Status::Ok;
}

bool ota_is_available(const Config& boot_cfg) noexcept {
    (void)boot_cfg;
    if (!ota::Service::instance().initialized()) return false;
    return Loader::instance().current_slot() != Layout::kNoSlot;
}

Status confirm_self(const Config& boot_cfg) noexcept {
    const uint8_t slot = Loader::instance().current_slot();
    if (slot == Layout::kNoSlot) {
        // Заводская прошивка: подтверждать нечего.
        return Status::NotFound;
    }
    // Та же проверка, что и в fill_ota_config: под несовместимым загрузчиком
    // не подтверждаем загрузку и не работаем с его метаданными.
    if (boot_cfg.storage == nullptr ||
        !image_layout_matches(*boot_cfg.storage, boot_cfg.layout.boot_offset,
                              boot_cfg.layout.boot_size, boot_cfg.layout)) {
        return Status::NotSupported;
    }
    if (!ota::Service::instance().initialized()) return Status::Unavailable;

    ota::BootInfo bi{};
    const Status bst = ota::Service::instance().boot_check(bi);
    if (bst != Status::Ok) return bst;

    if (!bi.valid) {
        // Метки о слоте нет: загрузчик пустил нас как «образ без метки» и
        // считал попытки в резервных регистрах. То, что мы дошли до этой
        // строки, — доказательство работоспособности, значит счётчик нужно
        // обнулить, иначе после нескольких перезагрузок загрузчик перестанет
        // грузить исправную прошивку.
        const platform::WatchdogOps* wd = platform::ops().watchdog;
        if (wd != nullptr && wd->note_write != nullptr) {
            (void)wd->note_write(boot_cfg.note_base + ota::kNoteIdxMagic,
                                 ota::kNoteMagic);
            (void)wd->note_write(boot_cfg.note_base + ota::kNoteIdxSlot, slot);
            (void)wd->note_write(boot_cfg.note_base + ota::kNoteIdxAttempts, 0u);
            (void)wd->note_write(boot_cfg.note_base + ota::kNoteIdxState, 0xFFu);
        }
        return Status::Ok;
    }

    if (!bi.trial) {
        // Загрузка не пробная: подтверждать нечего.
        return Status::Ok;
    }

    const Status cst = ota::Service::instance().confirm_running();
    return (cst == Status::Ok) ? Status::Ok : Status::NotSupported;
}

} // namespace embed::boot
