// Метаданные OTA: журнал в одном секторе, append вместо стирания.
#include "os/ota/ota_storage.hpp"

#include <cstdio>
#include <cstring>

using namespace embed;

namespace {

int g_failed = 0;
int g_total = 0;
void check(const char* what, bool ok) {
    ++g_total;
    if (!ok) ++g_failed;
    std::printf("  [%s] %s\n", ok ? "OK  " : "FAIL", what);
}

class CountingStorage final : public ota::Storage {
public:
    CountingStorage(ota::Storage& inner, uint32_t cap, uint32_t page)
        : inner_(inner), cap_(cap), page_(page) {}
    uint32_t capacity() const noexcept override { return cap_; }
    uint32_t page_size() const noexcept override { return page_; }
    uint32_t write_granularity() const noexcept override { return 1u; }
    const char* name() const noexcept override { return "counting"; }
    Status erase(uint32_t off, uint32_t len) noexcept override {
        if (fail_after_ == 0u) return Status::HardwareError;
        if (fail_after_ != 0xFFFFFFFFu) --fail_after_;
        ++erases_;
        return inner_.erase(off, len);
    }
    Status write(uint32_t off, const void* data, uint32_t len) noexcept override {
        if (fail_after_ == 0u) return Status::HardwareError;
        if (fail_after_ != 0xFFFFFFFFu) --fail_after_;
        ++writes_;
        return inner_.write(off, data, len);
    }
    Status read(uint32_t off, void* data, uint32_t len) noexcept override {
        return inner_.read(off, data, len);
    }
    void fail_after(uint32_t n) noexcept { fail_after_ = n; }
    uint32_t erases() const noexcept { return erases_; }
    uint32_t writes() const noexcept { return writes_; }
private:
    ota::Storage& inner_;
    uint32_t cap_;
    uint32_t page_;
    uint32_t erases_ = 0u;
    uint32_t writes_ = 0u;
    uint32_t fail_after_ = 0xFFFFFFFFu;
};

/// Модель обрыва питания: primary уже стёрт, запись в него падает, backup цел.
class PowerLossStorage final : public ota::Storage {
public:
    explicit PowerLossStorage(ota::MemoryStorage& inner) : inner_(inner) {}
    uint32_t capacity() const noexcept override { return inner_.capacity(); }
    uint32_t page_size() const noexcept override { return inner_.page_size(); }
    uint32_t write_granularity() const noexcept override { return inner_.write_granularity(); }
    const char* name() const noexcept override { return "power-loss"; }
    Status erase(uint32_t off, uint32_t len) noexcept override {
        if (off == 0u) primary_erased_ = true;
        return inner_.erase(off, len);
    }
    Status write(uint32_t off, const void* data, uint32_t len) noexcept override {
        if (fail_primary_ && primary_erased_ && off < 16u * 1024u) {
            if (allowed_primary_writes_ == 0u) return Status::HardwareError;
            if (allowed_primary_writes_ != 0xFFFFFFFFu) --allowed_primary_writes_;
        }
        return inner_.write(off, data, len);
    }
    Status read(uint32_t off, void* data, uint32_t len) noexcept override {
        return inner_.read(off, data, len);
    }
    void fail_primary(bool on) noexcept { fail_primary_ = on; }
    void clear_primary_erased() noexcept { primary_erased_ = false; }
    void allow_primary_writes(uint32_t n) noexcept { allowed_primary_writes_ = n; }
private:
    ota::MemoryStorage& inner_;
    bool fail_primary_ = false;
    bool primary_erased_ = false;
    uint32_t allowed_primary_writes_ = 0u;
};

/// Носитель, у которого запись в backup всегда отказывает: проверяем, что
/// восстановление primary не стирает единственную годную копию backup.
class FailBackupWriteStorage final : public ota::Storage {
public:
    FailBackupWriteStorage(ota::Storage& inner, uint32_t backup_offset)
        : inner_(inner), backup_offset_(backup_offset) {}
    uint32_t capacity() const noexcept override { return inner_.capacity(); }
    uint32_t page_size() const noexcept override { return inner_.page_size(); }
    uint32_t write_granularity() const noexcept override {
        return inner_.write_granularity();
    }
    const char* name() const noexcept override { return "fail-backup-write"; }
    Status erase(uint32_t off, uint32_t len) noexcept override {
        return inner_.erase(off, len);
    }
    Status write(uint32_t off, const void* data, uint32_t len) noexcept override {
        if (off >= backup_offset_) return Status::HardwareError;
        return inner_.write(off, data, len);
    }
    Status read(uint32_t off, void* data, uint32_t len) noexcept override {
        return inner_.read(off, data, len);
    }
private:
    ota::Storage& inner_;
    uint32_t backup_offset_;
};

/// Запись в primary возвращает Ok, но пишет испорченную запись: проверяем,
/// что compact() замечает это чтением и не стирает backup.
class CorruptPrimaryWriteStorage final : public ota::Storage {
public:
    explicit CorruptPrimaryWriteStorage(ota::Storage& inner) : inner_(inner) {}
    uint32_t capacity() const noexcept override { return inner_.capacity(); }
    uint32_t page_size() const noexcept override { return inner_.page_size(); }
    uint32_t write_granularity() const noexcept override {
        return inner_.write_granularity();
    }
    const char* name() const noexcept override { return "corrupt-primary"; }
    Status erase(uint32_t off, uint32_t len) noexcept override {
        if (off == 0u) primary_erased_ = true;
        return inner_.erase(off, len);
    }
    Status write(uint32_t off, const void* data, uint32_t len) noexcept override {
        if (corrupt_ && primary_erased_ && off < 16u * 1024u &&
            len <= sizeof(tmp_)) {
            std::memcpy(tmp_, data, len);
            tmp_[0] = static_cast<uint8_t>(tmp_[0] ^ 0xFFu);
            return inner_.write(off, tmp_, len);
        }
        return inner_.write(off, data, len);
    }
    Status read(uint32_t off, void* data, uint32_t len) noexcept override {
        return inner_.read(off, data, len);
    }
    void corrupt(bool on) noexcept { corrupt_ = on; }
private:
    ota::Storage& inner_;
    bool corrupt_ = true;
    bool primary_erased_ = false;
    uint8_t tmp_[256]{};
};

/// Стирание primary «проходит», но данные остаются: проверяем, что compact()
/// не пишет поверх недотёртого региона и сохраняет backup.
class StickyEraseStorage final : public ota::Storage {
public:
    explicit StickyEraseStorage(ota::Storage& inner) : inner_(inner) {}
    uint32_t capacity() const noexcept override { return inner_.capacity(); }
    uint32_t page_size() const noexcept override { return inner_.page_size(); }
    uint32_t write_granularity() const noexcept override {
        return inner_.write_granularity();
    }
    const char* name() const noexcept override { return "sticky-erase"; }
    Status erase(uint32_t off, uint32_t len) noexcept override {
        if (off == 0u && sticky_) return Status::Ok;
        if (off >= 16u * 1024u) ++backup_erases_;
        return inner_.erase(off, len);
    }
    Status write(uint32_t off, const void* data, uint32_t len) noexcept override {
        return inner_.write(off, data, len);
    }
    Status read(uint32_t off, void* data, uint32_t len) noexcept override {
        return inner_.read(off, data, len);
    }
    void sticky(bool on) noexcept { sticky_ = on; }
    uint32_t backup_erases() const noexcept { return backup_erases_; }
private:
    ota::Storage& inner_;
    bool sticky_ = true;
    uint32_t backup_erases_ = 0u;
};

constexpr uint32_t kCap = 64u * 1024u;
uint8_t g_mem[kCap]{};

ota::SlotRecord make_rec(uint32_t version) {
    ota::SlotRecord r{};
    r.slot = 0u;
    r.state = static_cast<uint8_t>(ota::proto::State::Idle);
    r.fw_version = version;
    r.image_size = 1024u;
    r.image_crc32 = 0x12345678u;
    return r;
}

ota::SlotRecord make_rec_slot(uint8_t slot, uint32_t version) {
    ota::SlotRecord r = make_rec(version);
    r.slot = slot;
    return r;
}

void put_record_at(ota::MemoryStorage& mem, uint32_t offset,
                   const ota::SlotRecord& rec) {
    uint8_t buf[ota::kSlotRecordSize]{};
    ota::encode_record(buf, rec);
    (void)mem.write(offset, buf, sizeof buf);
}

} // namespace

int main() {
    std::printf("=== OTA meta journal ===\n");

    ota::MemoryStorage mem;
    mem.attach(g_mem, sizeof(g_mem), false);
    CountingStorage storage(mem, sizeof(g_mem), 1024u);
    ota::SlotStore store;

    check("init 16K meta", store.init(&storage, 0u, 16u * 1024u) == Status::Ok);
    check("meta size", store.meta_size() == 16u * 1024u);

    ota::SlotRecord first = make_rec(1u);
    check("first store", store.store(0u, first) == Status::Ok);
    check("append does not erase", storage.erases() == 0u);
    check("one record is one write", storage.writes() == 1u);

    ota::SlotRecord out{};
    check("load first", store.load(0u, out) == Status::Ok && out.fw_version == 1u);
    check("other slot empty", store.load(1u, out) == Status::NotFound);

    // 204 записи по 80 Б — больше 16K: компакция.
    for (uint32_t i = 2u; i <= 300u; ++i) {
        ota::SlotRecord r = make_rec(i);
        if (store.store(0u, r) != Status::Ok) {
            check("fill store", false);
            break;
        }
    }
    check("compaction happened", storage.erases() >= 1u);
    check("latest survives compaction",
          store.load(0u, out) == Status::Ok && out.fw_version == 300u);

    // Обрыв записи: предыдущая запись цела.
    ota::SlotRecord keep = make_rec(301u);
    check("store before failure", store.store(0u, keep) == Status::Ok);
    storage.fail_after(0u);
    ota::SlotRecord bad = make_rec(999u);
    check("write failure rejected", store.store(0u, bad) != Status::Ok);
    storage.fail_after(0xFFFFFFFFu);
    check("previous value intact after failure",
          store.load(0u, out) == Status::Ok && out.fw_version == 301u);

    static uint8_t big_mem[1024u * 1024u]{};
    ota::MemoryStorage big;
    big.attach(big_mem, sizeof(big_mem), false);
    uint32_t so[2] = {64u * 1024u, 512u * 1024u};
    uint32_t sc[2] = {448u * 1024u, 384u * 1024u};
    const ota::LayoutCheck lc = ota::check_layout(big, 16u * 1024u,
                                                   16u * 1024u, so, sc);
    check("F4 layout check", lc.ok && lc.image_limit == 384u * 1024u);
    // Резервная область метаданных: допустимая вне слотов и отвергаемая при
    // пересечении со слотом/primary/за пределами носителя.
    check("F4 layout with backup",
          ota::check_layout(big, 16u * 1024u, 16u * 1024u, so, sc,
                            32u * 1024u, 16u * 1024u).ok);
    check("layout backup over slot rejected",
          !ota::check_layout(big, 16u * 1024u, 16u * 1024u, so, sc,
                             so[0], 16u * 1024u).ok);
    check("layout backup over primary rejected",
          !ota::check_layout(big, 16u * 1024u, 16u * 1024u, so, sc,
                             16u * 1024u, 16u * 1024u).ok);
    check("layout backup outside capacity rejected",
          !ota::check_layout(big, 16u * 1024u, 16u * 1024u, so, sc,
                             (1024u * 1024u) - 8u * 1024u, 16u * 1024u).ok);

#if MCFRAME_META_BACKUP
    // Power-loss посреди компакции: primary стёрт, backup записан.
    ota::MemoryStorage loss_mem;
    loss_mem.attach(g_mem, sizeof(g_mem), false);
    PowerLossStorage loss(loss_mem);
    ota::SlotStore ls;
    check("backup init",
          ls.init(&loss, 0u, 16u * 1024u, 16u * 1024u, 16u * 1024u) == Status::Ok);
    // Пишем до первой компакции: primary будет стёрт, запись оборвана.
    uint32_t committed = 0u;
    bool lost_power = false;
    for (uint32_t i = 1u; i <= 1000u; ++i) {
        loss.clear_primary_erased();
        loss.fail_primary(true);
        ota::SlotRecord r = make_rec(i);
        const Status st = ls.store(0u, r);
        if (st != Status::Ok) {
            lost_power = true;
            committed = i - 1u;
            break;
        }
        loss.fail_primary(false);
        committed = i;
    }
    check("power loss during compaction", lost_power && committed > 0u);
    loss.fail_primary(false);
    ota::SlotRecord before{};
    check("backup latest before loss",
          ls.load(0u, before) == Status::Ok && before.fw_version == committed);

    // Новый экземпляр: primary повреждён, читает backup.
    ota::SlotStore recovered;
    check("backup recovery init",
          recovered.init(&loss, 0u, 16u * 1024u, 16u * 1024u, 16u * 1024u) == Status::Ok);
    ota::SlotRecord rec{};
    check("backup recovery keeps latest",
          recovered.load(0u, rec) == Status::Ok && rec.fw_version == committed);
    check("backup offset/size", recovered.backup_offset() == 16u * 1024u &&
                                recovered.backup_size() == 16u * 1024u);

    // Обрыв после первой из двух записей снимка: нельзя принять за «меньше слотов».
    ota::MemoryStorage partial_mem;
    partial_mem.attach(g_mem, sizeof(g_mem), false);
    PowerLossStorage partial(partial_mem);
    ota::SlotStore ps;
    check("partial backup init",
          ps.init(&partial, 0u, 16u * 1024u, 16u * 1024u, 16u * 1024u) == Status::Ok);
    for (uint32_t i = 1u; i <= 300u; ++i) {
        (void)ps.store(0u, make_rec(i));
        (void)ps.store(1u, make_rec_slot(1u, i));
    }
    uint32_t partial_committed = 300u;
    bool partial_failed = false;
    for (uint32_t i = 301u; i <= 1000u; ++i) {
        partial.clear_primary_erased();
        partial.fail_primary(true);
        partial.allow_primary_writes(1u);
        if (ps.store(0u, make_rec(i)) != Status::Ok) {
            partial_failed = true;
            partial_committed = i - 1u;
            break;
        }
        partial.fail_primary(false);
    }
    partial.fail_primary(false);
    check("partial rewrite fails", partial_failed);
    ota::SlotStore prs;
    check("partial recovery init",
          prs.init(&partial, 0u, 16u * 1024u, 16u * 1024u, 16u * 1024u) == Status::Ok);
    ota::SlotRecord r0{}, r1{};
    check("partial recovery slot0",
          prs.load(0u, r0) == Status::Ok && r0.fw_version == partial_committed);
    check("partial recovery slot1",
          prs.load(1u, r1) == Status::Ok && r1.fw_version == 300u);
#else
    // OFF: backup-регион не используется. init игнорирует backup_offset/size,
    // а запись/компакция не должны трогать память за пределами primary.
    for (uint32_t i = 0u; i < 16u * 1024u; ++i) {
        g_mem[16u * 1024u + i] = 0xA5u;
    }
    ota::MemoryStorage off_mem;
    off_mem.attach(g_mem, sizeof(g_mem), false);
    CountingStorage off_storage(off_mem, sizeof(g_mem), 1024u);
    ota::SlotStore off_store;
    check("backup OFF init accepts arguments",
          off_store.init(&off_storage, 0u, 16u * 1024u,
                         16u * 1024u, 16u * 1024u) == Status::Ok);
    check("backup OFF ignores backup args",
          off_store.backup_offset() == 0u && off_store.backup_size() == 0u);
    for (uint32_t i = 1u; i <= 300u; ++i) {
        if (off_store.store(0u, make_rec(i)) != Status::Ok) {
            check("backup OFF fill store", false);
            break;
        }
    }
    check("backup OFF compacts primary", off_storage.erases() >= 1u);
    check("backup OFF latest survives",
          off_store.load(0u, out) == Status::Ok && out.fw_version == 300u);
    bool backup_untouched = true;
    for (uint32_t i = 0u; i < 16u * 1024u; ++i) {
        if (g_mem[16u * 1024u + i] != 0xA5u) { backup_untouched = false; break; }
    }
    check("backup OFF leaves backup region untouched", backup_untouched);
#endif

#if MCFRAME_META_BACKUP
    // ── Битый primary не должен откатывать к устаревшему backup ──
    {
        ota::MemoryStorage mem2;
        mem2.attach(g_mem, sizeof(g_mem), false);

        ota::SlotRecord p0 = make_rec_slot(0u, 10u);
        p0.seq = 10u;
        put_record_at(mem2, 0u, p0);
        ota::SlotRecord p1 = make_rec_slot(1u, 20u);
        p1.seq = 11u;
        put_record_at(mem2, ota::kSlotRecordSize, p1);
        ota::SlotRecord p0new = make_rec_slot(0u, 30u);
        p0new.seq = 12u;
        put_record_at(mem2, 2u * ota::kSlotRecordSize, p0new);

        // Backup остался от прошлой компакции и старше записей primary.
        ota::SlotRecord b0 = make_rec_slot(0u, 5u);
        b0.seq = 5u;
        put_record_at(mem2, 16u * 1024u, b0);
        ota::SlotRecord b1 = make_rec_slot(1u, 15u);
        b1.seq = 6u;
        put_record_at(mem2, 16u * 1024u + ota::kSlotRecordSize, b1);

        // Хвост primary повреждён обрывом append.
        const uint8_t bad[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};
        (void)mem2.write(3u * ota::kSlotRecordSize, bad, sizeof bad);

        ota::SlotStore stale;
        check("stale backup init",
              stale.init(&mem2, 0u, 16u * 1024u, 16u * 1024u,
                         16u * 1024u) == Status::Ok);
        ota::SlotRecord s0{}, s1{};
        check("новая запись primary не потеряна",
              stale.load(0u, s0) == Status::Ok && s0.fw_version == 30u);
        check("второй слот не откатился к старому backup",
              stale.load(1u, s1) == Status::Ok && s1.fw_version == 20u);
    }

    // ── Primary пуст: backup обязан подставить обе записи ──
    {
        ota::MemoryStorage mem3;
        mem3.attach(g_mem, sizeof(g_mem), false);
        ota::SlotRecord b0 = make_rec_slot(0u, 77u);
        b0.seq = 7u;
        put_record_at(mem3, 16u * 1024u, b0);
        ota::SlotRecord b1 = make_rec_slot(1u, 88u);
        b1.seq = 8u;
        put_record_at(mem3, 16u * 1024u + ota::kSlotRecordSize, b1);

        ota::SlotStore fallback;
        check("empty primary fallback init",
              fallback.init(&mem3, 0u, 16u * 1024u, 16u * 1024u,
                            16u * 1024u) == Status::Ok);
        ota::SlotRecord f0{}, f1{};
        check("fallback slot0 из backup",
              fallback.load(0u, f0) == Status::Ok && f0.fw_version == 77u);
        check("fallback slot1 из backup",
              fallback.load(1u, f1) == Status::Ok && f1.fw_version == 88u);
    }

    // ── Восстановление primary не смеет стирать единственную копию backup ──
    {
        ota::MemoryStorage mem4;
        mem4.attach(g_mem, sizeof(g_mem), false);

        ota::SlotRecord p0 = make_rec_slot(0u, 10u);
        p0.seq = 10u;
        put_record_at(mem4, 0u, p0);
        ota::SlotRecord b0 = make_rec_slot(0u, 10u);
        b0.seq = 10u;
        put_record_at(mem4, 16u * 1024u, b0);
        ota::SlotRecord b1 = make_rec_slot(1u, 20u);
        b1.seq = 10u;
        put_record_at(mem4, 16u * 1024u + ota::kSlotRecordSize, b1);

        FailBackupWriteStorage fail_backup(mem4, 16u * 1024u);
        ota::SlotStore recover;
        check("recovery init",
              recover.init(&fail_backup, 0u, 16u * 1024u, 16u * 1024u,
                           16u * 1024u) == Status::Ok);
        ota::SlotRecord add = make_rec_slot(0u, 40u);
        check("запись после восстановления проходит",
              recover.store(0u, add) == Status::Ok);
        ota::SlotRecord r0{}, r1{};
        check("slot0 после восстановления",
              recover.load(0u, r0) == Status::Ok && r0.fw_version == 40u);
        check("slot1 из backup пережил восстановление",
              recover.load(1u, r1) == Status::Ok && r1.fw_version == 20u);
    }
    // ── Проверка после записи: битый primary не должен стоить backup ──
    {
        ota::MemoryStorage mem5;
        mem5.attach(g_mem, sizeof(g_mem), false);
        CorruptPrimaryWriteStorage corrupt(mem5);
        ota::SlotStore cs;
        check("corrupt-write init",
              cs.init(&corrupt, 0u, 16u * 1024u, 16u * 1024u,
                      16u * 1024u) == Status::Ok);
        uint32_t committed = 0u;
        bool failed = false;
        for (uint32_t i = 1u; i <= 400u; ++i) {
            ota::SlotRecord r = make_rec(i);
            if (cs.store(0u, r) != Status::Ok) {
                failed = true;
                committed = i - 1u;
                break;
            }
            committed = i;
        }
        check("corrupt primary write detected", failed && committed > 0u);
        corrupt.corrupt(false);
        ota::SlotStore recovered;
        check("corrupt-write recovery init",
              recovered.init(&corrupt, 0u, 16u * 1024u, 16u * 1024u,
                             16u * 1024u) == Status::Ok);
        ota::SlotRecord rec{};
        check("backup пережил битую запись primary",
              recovered.load(0u, rec) == Status::Ok &&
              rec.fw_version == committed);
    }

    // ── Проверка после стирания: недостёртый primary не затирает backup ──
    {
        ota::MemoryStorage mem6;
        mem6.attach(g_mem, sizeof(g_mem), false);
        StickyEraseStorage sticky(mem6);
        ota::SlotStore ss;
        check("sticky-erase init",
              ss.init(&sticky, 0u, 16u * 1024u, 16u * 1024u,
                      16u * 1024u) == Status::Ok);
        uint32_t committed = 0u;
        bool failed = false;
        uint32_t backup_before = 0u;
        uint32_t backup_after = 0u;
        for (uint32_t i = 1u; i <= 400u; ++i) {
            ota::SlotRecord r = make_rec(i);
            backup_before = sticky.backup_erases();
            if (ss.store(0u, r) != Status::Ok) {
                failed = true;
                committed = i - 1u;
                backup_after = sticky.backup_erases();
                break;
            }
            committed = i;
        }
        check("недостёртый primary detected", failed && committed > 0u);
        (void)backup_before;
        (void)backup_after;
        uint8_t bbuf[ota::kSlotRecordSize]{};
        ota::SlotRecord brec{};
        check("backup содержит актуальную запись после ошибки",
              mem6.read(16u * 1024u, bbuf, sizeof bbuf) == Status::Ok &&
              ota::decode_record(bbuf, brec) &&
              brec.fw_version == committed);
        sticky.sticky(false);
        ota::SlotStore recovered;
        check("sticky-erase recovery init",
              recovered.init(&sticky, 0u, 16u * 1024u, 16u * 1024u,
                             16u * 1024u) == Status::Ok);
        ota::SlotRecord rec{};
        check("данные доступны после недостёртого primary",
              recovered.load(0u, rec) == Status::Ok &&
              rec.fw_version == committed);
    }
#endif

    std::printf("%d/%d проверок пройдено%s\n", g_total - g_failed, g_total,
                g_failed == 0 ? " — все тесты пройдены" : " — ЕСТЬ ОШИБКИ");
    return g_failed == 0 ? 0 : 1;
}
