// NVS: две копии банка, CRC, wear leveling, атомарность.
#include "os/nvs/nvs.hpp"
#include "os/nvs/nvs_cipher.hpp"
#include "os/net/ca_store.hpp"
#include "os/crypto/crc.hpp"
#include "os/crypto/aes.hpp"
#include "os/crypto/hmac.hpp"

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

class FaultStorage final : public ota::Storage {
public:
    explicit FaultStorage(ota::Storage& inner) noexcept : inner_(inner) {}
    uint32_t capacity() const noexcept override { return inner_.capacity(); }
    uint32_t page_size() const noexcept override { return inner_.page_size(); }
    uint32_t write_granularity() const noexcept override { return inner_.write_granularity(); }
    const char* name() const noexcept override { return "fault"; }
    Status erase(uint32_t off, uint32_t len) noexcept override { return inner_.erase(off, len); }
    Status write(uint32_t off, const void* data, uint32_t len) noexcept override {
        if (fail_after_ == 0u) return Status::HardwareError;
        if (fail_after_ != 0xFFFFFFFFu) --fail_after_;
        return inner_.write(off, data, len);
    }
    Status read(uint32_t off, void* data, uint32_t len) noexcept override {
        return inner_.read(off, data, len);
    }
    void fail_after(uint32_t n) noexcept { fail_after_ = n; }
private:
    ota::Storage& inner_;
    uint32_t fail_after_ = 0xFFFFFFFFu;
};

/// Носитель-обёртка, считающий begin()/end(): проверяет, что неудачный
/// init() не оставляет носитель открытым.
class TrackStorage final : public ota::Storage {
public:
    explicit TrackStorage(ota::Storage& inner) noexcept : inner_(inner) {}
    Status begin() noexcept override { ++begins_; return Status::Ok; }
    void end() noexcept override { ++ends_; }
    uint32_t capacity() const noexcept override { return inner_.capacity(); }
    uint32_t page_size() const noexcept override { return inner_.page_size(); }
    uint32_t write_granularity() const noexcept override { return inner_.write_granularity(); }
    const char* name() const noexcept override { return "track"; }
    Status erase(uint32_t off, uint32_t len) noexcept override { return inner_.erase(off, len); }
    Status write(uint32_t off, const void* data, uint32_t len) noexcept override {
        return inner_.write(off, data, len);
    }
    Status read(uint32_t off, void* data, uint32_t len) noexcept override {
        return inner_.read(off, data, len);
    }
    uint32_t begins() const noexcept { return begins_; }
    uint32_t ends() const noexcept { return ends_; }
private:
    ota::Storage& inner_;
    uint32_t begins_ = 0u;
    uint32_t ends_ = 0u;
};

constexpr uint32_t kBank = 4096u;
uint8_t g_mem[2u * kBank]{};
uint8_t g_mem2[2u * kBank]{};
uint8_t g_mem3[2u * 8192u]{};
uint8_t g_mem4[2u * kBank]{};

bool contains_bytes(const uint8_t* hay, Size hay_len, const char* needle) {
    const Size n = std::strlen(needle);
    if (n == 0u || n > hay_len) return false;
    for (Size i = 0u; i + n <= hay_len; ++i) {
        if (std::memcmp(hay + i, needle, n) == 0) return true;
    }
    return false;
}

uint16_t test_get_u16(const uint8_t* p) noexcept {
    return uint16_t(p[0]) | uint16_t(uint16_t(p[1]) << 8);
}
uint32_t test_get_u32(const uint8_t* p) noexcept {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
           (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
void test_fix_record_crc(uint8_t* rec) noexcept {
    const uint32_t key_len = rec[4];
    const uint32_t value_len = test_get_u16(rec + 6u);
    const uint32_t data_len =
        nvs::kRecordHeaderSize + ((key_len + 3u) & ~3u) + value_len;
    rec[16] = rec[17] = rec[18] = rec[19] = 0u;
    const uint32_t c = crypto::Crc32Zlib::compute(rec, data_len);
    rec[16] = static_cast<uint8_t>(c);
    rec[17] = static_cast<uint8_t>(c >> 8);
    rec[18] = static_cast<uint8_t>(c >> 16);
    rec[19] = static_cast<uint8_t>(c >> 24);
}

void test_put_u16(uint8_t* p, uint16_t v) noexcept {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
}
void test_put_u32(uint8_t* p, uint32_t v) noexcept {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16);
    p[3] = static_cast<uint8_t>(v >> 24);
}
void test_put_u64(uint8_t* p, uint64_t v) noexcept {
    for (uint8_t i = 0u; i < 8u; ++i) p[i] = static_cast<uint8_t>(v >> (8u * i));
}
uint64_t test_make_nonce(uint32_t seq, uint32_t bank, uint32_t pos) noexcept {
    return (uint64_t(seq) << 32u) ^ (uint64_t(bank) << 63u) ^ uint64_t(pos);
}

bool test_seal_legacy(const uint8_t key[32], uint64_t nonce, const char* aad,
                      const uint8_t* plain, Size len, uint8_t* out) noexcept {
    uint8_t iv[16]{};
    for (uint8_t i = 0u; i < 8u; ++i) iv[i] = static_cast<uint8_t>(nonce >> (8u * i));
    crypto::Aes<crypto::AesKeySize::Aes128, crypto::AesMode::Ctr, false, false>
        aes(key, iv);
    if (!aes.valid()) return false;
    Size out_len = 0u;
    if (len != 0u) {
        const Status st = aes.encrypt(plain, len, out, len, &out_len);
        if (st != Status::Ok || out_len != len) return false;
    }
    crypto::HmacSha256 hmac(key + 16u, 16u);
    hmac.update(aad, std::strlen(aad));
    hmac.update(out, len);
    uint8_t tag[crypto::HmacSha256OutSize]{};
    hmac.finalize(tag);
    std::memcpy(out + len, tag, nvs::AesCtrHmac::TagSize);
    return true;
}

bool test_write_legacy_v2_bank(uint8_t* mem, Size mem_size, uint32_t bank,
                               const uint8_t key32[32], const char* key,
                               const char* value, uint16_t record_flags,
                               uint32_t bank_seq, uint64_t record_nonce) noexcept {
    if (mem == nullptr || mem_size < 2u * kBank || bank > 1u ||
        key == nullptr || value == nullptr) return false;
    const Size key_len = std::strlen(key);
    const Size plain_len = std::strlen(value);
    if (key_len == 0u || key_len > nvs::kMaxKeyLen || plain_len > nvs::kMaxValueLen) {
        return false;
    }
    const bool encrypted = (record_flags & 0x02u) != 0u;
    const Size value_len = plain_len + (encrypted ? nvs::AesCtrHmac::TagSize : 0u);

    uint8_t hdr[nvs::kBankHeaderSize]{};
    std::memset(hdr, 0xFF, sizeof(hdr));
    test_put_u32(hdr, 0x4E564232u);  // "NVB2"
    test_put_u16(hdr + 4u, 2u);
    test_put_u16(hdr + 6u, 1u);
    test_put_u32(hdr + 8u, bank_seq);
    test_put_u32(hdr + 12u, nvs::kBankFlagEncrypted);
    test_put_u32(hdr + 28u, crypto::Crc32Zlib::compute(hdr, 28u));
    std::memcpy(mem + bank * kBank, hdr, sizeof(hdr));

    const uint32_t key_pad = static_cast<uint32_t>((key_len + 3u) & ~3u);
    const uint32_t data_len = nvs::kRecordHeaderSize + key_pad +
                              static_cast<uint32_t>(value_len);
    uint8_t rec[640]{};
    if (data_len > sizeof(rec) || data_len > kBank - nvs::kBankHeaderSize) return false;
    test_put_u32(rec, nvs::kRecordMagic);
    rec[4] = static_cast<uint8_t>(key_len);
    rec[5] = static_cast<uint8_t>(record_flags);
    test_put_u16(rec + 6u, static_cast<uint16_t>(value_len));
    test_put_u64(rec + 8u, record_nonce);
    test_put_u32(rec + 20u, 0u);
    std::memcpy(rec + nvs::kRecordHeaderSize, key, key_len);
    uint8_t* value_at = rec + nvs::kRecordHeaderSize + key_pad;
    if (encrypted) {
        if (!test_seal_legacy(key32, record_nonce, key,
                              reinterpret_cast<const uint8_t*>(value),
                              plain_len, value_at)) {
            return false;
        }
    } else {
        std::memcpy(value_at, value, plain_len);
    }
    test_fix_record_crc(rec);
    std::memcpy(mem + bank * kBank + nvs::kBankHeaderSize, rec, data_len);
    return true;
}

bool test_write_legacy_v1_bank(uint8_t* mem, Size mem_size, uint32_t bank,
                               uint32_t bank_seq, const char* key,
                               const char* value) noexcept {
    if (mem == nullptr || mem_size < 2u * kBank || bank > 1u ||
        key == nullptr || value == nullptr) return false;
    const Size key_len = std::strlen(key);
    const Size value_len = std::strlen(value);
    if (key_len == 0u || key_len >= 16u || value_len > nvs::kMaxValueLen) return false;

    uint8_t hdr[nvs::kBankHeaderSize]{};
    std::memset(hdr, 0xFF, sizeof(hdr));
    test_put_u32(hdr, 0x4E564231u);  // "NVB1"
    test_put_u16(hdr + 4u, 1u);
    test_put_u32(hdr + 6u, bank_seq);
    test_put_u32(hdr + 10u, crypto::Crc32Zlib::compute(hdr, 10u));
    std::memcpy(mem + bank * kBank, hdr, sizeof(hdr));

    uint8_t rec[640]{};
    const uint32_t total = 32u + static_cast<uint32_t>((value_len + 3u) & ~3u);
    if (total > sizeof(rec) || total > kBank - nvs::kBankHeaderSize) return false;
    test_put_u32(rec, 0x4E565331u);  // "NVS1"
    std::memcpy(rec + 4u, key, key_len);
    test_put_u16(rec + 20u, static_cast<uint16_t>(value_len));
    test_put_u16(rec + 22u, 0u);
    test_put_u32(rec + 28u, crypto::Crc32Zlib::compute(rec, 28u));
    std::memcpy(rec + 32u, value, value_len);
    std::memcpy(mem + bank * kBank + nvs::kBankHeaderSize, rec, total);
    return true;
}

nvs::Store* g_migrate_store = nullptr;
Status migrate_add_key(void*, uint16_t from, uint16_t to) noexcept {
    if (from == 1u && to == 2u && g_migrate_store != nullptr) {
        return g_migrate_store->set("schema_added", "yes", 3u);
    }
    return Status::InvalidArg;
}
}

int main() {
    ota::MemoryStorage mem;
    mem.attach(g_mem, sizeof(g_mem), false);
    nvs::Store store;
    nvs::Config cfg{&mem, kBank};
    check("init", store.init(cfg) == Status::Ok);
    check("empty", !store.contains("wifi_ssid"));

    const char* ssid = "MCFrame";
    check("set ssid", store.set("wifi_ssid", ssid, std::strlen(ssid)) == Status::Ok);
    char buf[64]{};
    Size len = 0u;
    check("get ssid", store.get("wifi_ssid", buf, sizeof(buf), len) == Status::Ok &&
                      len == std::strlen(ssid) && std::memcmp(buf, ssid, len) == 0);

    const char* pass = "secret123";
    check("set pass", store.set("wifi_pass", pass, std::strlen(pass)) == Status::Ok);
    check("overwrite", store.set("wifi_ssid", "C3", 2u) == Status::Ok);
    check("get overwrite", store.get("wifi_ssid", buf, sizeof(buf), len) == Status::Ok &&
                           len == 2u && buf[0] == 'C' && buf[1] == '3');
    check("erase", store.erase_key("wifi_pass") == Status::Ok);
    check("erased", !store.contains("wifi_pass"));

    // Заполняем банк так, чтобы сработала компакция.
    char key[8]{};
    char value[64]{};
    for (uint32_t i = 0u; i < 12u; ++i) {
        std::snprintf(key, sizeof(key), "k%u", static_cast<unsigned>(i));
        std::memset(value, static_cast<int>('a' + i), sizeof(value));
        check("fill", store.set(key, value, sizeof(value)) == Status::Ok);
    }
    check("count", store.key_count() == 13u);
    check("old survives compaction",
          store.get("wifi_ssid", buf, sizeof(buf), len) == Status::Ok && len == 2u);

    // Перезапуск: те же данные читаются из носителя.
    store.deinit();
    nvs::Store again;
    check("reinit", again.init(cfg) == Status::Ok);
    check("persist", again.contains("wifi_ssid") && again.contains("k11"));

    // Сбой питания на записи: новая запись не появляется, старая цела.
    FaultStorage fault(mem);
    nvs::Store power;
    check("power init", power.init({&fault, kBank}) == Status::Ok);
    fault.fail_after(0u);
    const Status failed = power.set("wifi_ssid", "lost", 4u);
    check("write rejected", failed != Status::Ok);
    power.deinit();

    nvs::Store recover;
    check("recover init", recover.init(cfg) == Status::Ok);
    check("old value intact", recover.get("wifi_ssid", buf, sizeof(buf), len) == Status::Ok &&
                              len == 2u && buf[0] == 'C');

    {
        ota::MemoryStorage mem2;
        mem2.attach(g_mem2, sizeof(g_mem2), false);
        nvs::Store ns;
        check("ns init", ns.init({&mem2, kBank}) == Status::Ok);
        nvs::Namespace wifi = ns.open_namespace("wifi");
        nvs::Namespace app  = ns.open_namespace("app");
        check("ns valid", wifi.valid() && app.valid());
        check("ns wifi set", wifi.set("ssid", "home", 4u) == Status::Ok);
        check("ns app set", app.set("ssid", "dev", 3u) == Status::Ok);
        char nb[16]{};
        Size nl = 0u;
        check("ns wifi get", wifi.get("ssid", nb, sizeof(nb), nl) == Status::Ok &&
                             nl == 4u && std::memcmp(nb, "home", 4u) == 0);
        check("ns app get", app.get("ssid", nb, sizeof(nb), nl) == Status::Ok &&
                            nl == 3u && std::memcmp(nb, "dev", 3u) == 0);
        check("ns does not leak to default", !ns.contains("ssid"));
        check("ns key count", ns.key_count() == 2u);
        check("bad namespace rejected", !ns.open_namespace("bad/name").valid());
        check("empty namespace is default", ns.open_namespace("").valid());
    }

    {
        ota::MemoryStorage mem3;
        mem3.attach(g_mem3, sizeof(g_mem3), false);
        nvs::Store blobs;
        check("blob init", blobs.init({&mem3, 8192u}) == Status::Ok);
        uint8_t blob[300]{};
        for (uint32_t i = 0u; i < sizeof(blob); ++i) blob[i] = static_cast<uint8_t>(i * 7u);
        check("blob set", blobs.set_blob("fw/blob", blob, sizeof(blob)) == Status::Ok);
        uint8_t out[300]{};
        Size out_len = 0u;
        check("blob get", blobs.get_blob("fw/blob", out, sizeof(out), out_len) == Status::Ok &&
                          out_len == sizeof(blob) && std::memcmp(out, blob, sizeof(blob)) == 0);
        uint8_t small[100]{};
        check("blob too small buffer", blobs.get_blob("fw/blob", small, sizeof(small), out_len) ==
                                       Status::NoMemory);

        char k[8]{};
        char v[8]{};
        bool all_ok = true;
        for (uint32_t i = 0u; i < 63u; ++i) {
            std::snprintf(k, sizeof(k), "k%02u", static_cast<unsigned>(i));
            std::snprintf(v, sizeof(v), "v%02u", static_cast<unsigned>(i));
            if (blobs.set(k, v, std::strlen(v)) != Status::Ok) all_ok = false;
        }
        check("63 keys set", all_ok);
        check("keys count (blob + 63)", blobs.key_count() == 64u);
        check("last key readable", blobs.contains("k62"));
    }

    // Schema version + миграция.
    {
        ota::MemoryStorage mem4;
        mem4.attach(g_mem4, sizeof(g_mem4), false);
        nvs::Store v1;
        nvs::Config c1{&mem4, kBank};
        c1.schema_version = 1u;
        check("schema v1 init", v1.init(c1) == Status::Ok);
        check("schema v1 set", v1.set("old_key", "old", 3u) == Status::Ok);
        check("schema v1 value", v1.schema_version() == 1u);
        v1.deinit();

        nvs::Store v2;
        g_migrate_store = &v2;
        nvs::Config c2{&mem4, kBank};
        c2.schema_version = 2u;
        c2.migrate = &migrate_add_key;
        check("schema v2 migrate", v2.init(c2) == Status::Ok);
        check("schema v2 version", v2.schema_version() == 2u);
        check("schema old survives", v2.contains("old_key"));
        check("schema added key", v2.contains("schema_added"));
        v2.deinit();

        // Без callback понижение/повышение схемы — явная ошибка.
        nvs::Store v3;
        nvs::Config c3{&mem4, kBank};
        c3.schema_version = 3u;
        check("schema without migrate rejected",
              v3.init(c3) == Status::NotSupported);
        v3.deinit();
    }

    // Шифрование: открытый текст не лежит в носителе.
    {
        ota::MemoryStorage mem5;
        static uint8_t mem5_data[2u * kBank]{};
        mem5.attach(mem5_data, sizeof(mem5_data), false);

        uint8_t key[32]{};
        for (uint32_t i = 0u; i < sizeof(key); ++i) key[i] = static_cast<uint8_t>(i + 1u);
        nvs::AesCtrHmac cipher(key);

        nvs::Config ecfg{&mem5, kBank};
        ecfg.cipher = &cipher;
        nvs::Store enc;
        check("enc init", enc.init(ecfg) == Status::Ok);
        const char* secret = "TOP-SECRET-123";
        check("enc set", enc.set("secret", secret, std::strlen(secret)) == Status::Ok);
        char ebuf[32]{};
        Size elen = 0u;
        check("enc get", enc.get("secret", ebuf, sizeof(ebuf), elen) == Status::Ok &&
                         elen == std::strlen(secret) &&
                         std::memcmp(ebuf, secret, elen) == 0);
        check("enc plaintext absent", !contains_bytes(mem5_data, sizeof(mem5_data), secret));
        check("enc empty set", enc.set("empty", nullptr, 0u) == Status::Ok);
        check("enc empty get", enc.get("empty", ebuf, sizeof(ebuf), elen) == Status::Ok &&
                               elen == 0u);
        enc.deinit();

        nvs::Store enc2;
        check("enc reinit", enc2.init(ecfg) == Status::Ok);
        check("enc persists", enc2.get("secret", ebuf, sizeof(ebuf), elen) == Status::Ok &&
                              elen == std::strlen(secret));
        enc2.deinit();

        // Зашифрованный банк нельзя открыть без шифра: иначе запись
        // попала бы в журнал открытым текстом.
        static uint8_t enc_snapshot[sizeof(mem5_data)]{};
        std::memcpy(enc_snapshot, mem5_data, sizeof(mem5_data));
        nvs::Config ncfg{&mem5, kBank};
        ncfg.cipher = nullptr;
        nvs::Store plain_on_enc;
        check("enc no cipher init rejected",
              plain_on_enc.init(ncfg) == Status::NotSupported);
        check("enc no cipher writes nothing",
              std::memcmp(enc_snapshot, mem5_data, sizeof(mem5_data)) == 0);
        plain_on_enc.deinit();

        uint8_t wrong_key[32]{};
        for (uint32_t i = 0u; i < sizeof(wrong_key); ++i) wrong_key[i] = static_cast<uint8_t>(0xA0u + i);
        nvs::AesCtrHmac wrong(wrong_key);
        nvs::Config wcfg{&mem5, kBank};
        wcfg.cipher = &wrong;
        nvs::Store bad;
        check("enc wrong key init", bad.init(wcfg) == Status::Ok);
        check("enc wrong key rejected",
              bad.get("secret", ebuf, sizeof(ebuf), elen) == Status::Corruption);
        bad.deinit();
    }

    // Шифрование: компакция сохраняет шифрование записей.
    {
        static uint8_t enc_compact_data[2u * kBank]{};
        ota::MemoryStorage mem6;
        mem6.attach(enc_compact_data, sizeof(enc_compact_data), false);
        uint8_t ckey[32]{};
        for (uint32_t i = 0u; i < sizeof(ckey); ++i) ckey[i] = static_cast<uint8_t>(0x30u + i);
        nvs::AesCtrHmac compact_cipher(ckey);
        nvs::Config ccfg{&mem6, kBank};
        ccfg.cipher = &compact_cipher;
        nvs::Store compact_enc;
        check("enc compact init", compact_enc.init(ccfg) == Status::Ok);
        const char* compact_secret = "COMPACT-SECRET-42";
        bool compact_written = true;
        for (uint32_t i = 0u; i < 200u && compact_enc.bank_seq() == 1u; ++i) {
            if (compact_enc.set("secret", compact_secret,
                                std::strlen(compact_secret)) != Status::Ok) {
                compact_written = false;
                break;
            }
        }
        check("enc compact written", compact_written);
        check("enc compact happened", compact_enc.bank_seq() > 1u);
        char cb[32]{};
        Size clen = 0u;
        check("enc compact value",
              compact_enc.get("secret", cb, sizeof(cb), clen) == Status::Ok &&
              clen == std::strlen(compact_secret) &&
              std::memcmp(cb, compact_secret, clen) == 0);
        check("enc compact plaintext absent",
              !contains_bytes(enc_compact_data, sizeof(enc_compact_data), compact_secret));
        compact_enc.deinit();
        nvs::Store compact_again;
        check("enc compact reinit", compact_again.init(ccfg) == Status::Ok);
        check("enc compact persists",
              compact_again.get("secret", cb, sizeof(cb), clen) == Status::Ok &&
              clen == std::strlen(compact_secret));
        compact_again.deinit();
        uint8_t cwrong_key[32]{};
        for (uint32_t i = 0u; i < sizeof(cwrong_key); ++i) {
            cwrong_key[i] = static_cast<uint8_t>(0xA0u + i);
        }
        nvs::AesCtrHmac compact_wrong(cwrong_key);
        nvs::Config cwcfg{&mem6, kBank};
        cwcfg.cipher = &compact_wrong;
        nvs::Store compact_bad;
        check("enc compact wrong key init", compact_bad.init(cwcfg) == Status::Ok);
        check("enc compact wrong key rejected",
              compact_bad.get("secret", cb, sizeof(cb), clen) == Status::Corruption);
        compact_bad.deinit();
    }

    // Шифрование: аутентификация заголовка, nonce и флагов записи.
    {
        static uint8_t auth_data[2u * kBank]{};
        ota::MemoryStorage auth_mem;
        auth_mem.attach(auth_data, sizeof(auth_data), false);
        uint8_t akey[32]{};
        for (uint32_t i = 0u; i < sizeof(akey); ++i) {
            akey[i] = static_cast<uint8_t>(0x50u + i);
        }
        nvs::AesCtrHmac auth_cipher(akey);
        nvs::Config acfg{&auth_mem, kBank};
        acfg.cipher = &auth_cipher;
        nvs::Store auth;
        check("auth init", auth.init(acfg) == Status::Ok);
        const char* auth_secret = "AUTH-SECRET-123";
        check("auth set",
              auth.set("secret", auth_secret, std::strlen(auth_secret)) == Status::Ok);
        auth.deinit();

        uint8_t nct[32]{};
        uint8_t nout[32]{};
        Size nlen = 0u;
        check("cipher seal",
              auth_cipher.seal(0x1122334455667788ull, "aad", 3u,
                               auth_secret, std::strlen(auth_secret), nct) == Status::Ok);
        check("cipher wrong nonce rejected",
              auth_cipher.open(0x1122334455667789ull, "aad", 3u, nct,
                               std::strlen(auth_secret) + nvs::AesCtrHmac::TagSize,
                               nout, nlen) == Status::Corruption);

        static uint8_t auth_pristine[2u * kBank]{};
        std::memcpy(auth_pristine, auth_data, sizeof(auth_data));
        const uint32_t rec_off = nvs::kBankHeaderSize;
        check("auth record magic",
              test_get_u32(auth_data + rec_off) == nvs::kRecordMagic);
        check("auth bank encrypted",
              (test_get_u32(auth_data + 12u) & nvs::kBankFlagEncrypted) != 0u);
        char abuf[64]{};
        Size alen = 0u;

        // Лишний бит в flags покрыт MAC (AAD).
        std::memcpy(auth_data, auth_pristine, sizeof(auth_data));
        auth_data[rec_off + 5u] |= 0x04u;
        test_fix_record_crc(auth_data + rec_off);
        nvs::Store af;
        check("auth flags tamper init", af.init(acfg) == Status::Ok);
        check("auth flags tamper rejected",
              af.get("secret", abuf, sizeof(abuf), alen) == Status::Corruption);
        af.deinit();

        // Увеличенная value_len покрыта MAC (AAD).
        std::memcpy(auth_data, auth_pristine, sizeof(auth_data));
        const uint16_t tampered_vlen =
            static_cast<uint16_t>(test_get_u16(auth_data + rec_off + 6u) + 1u);
        auth_data[rec_off + 6u] = static_cast<uint8_t>(tampered_vlen);
        auth_data[rec_off + 7u] = static_cast<uint8_t>(tampered_vlen >> 8);
        test_fix_record_crc(auth_data + rec_off);
        nvs::Store av;
        check("auth value length tamper init", av.init(acfg) == Status::Ok);
        check("auth value length tamper rejected",
              av.get("secret", abuf, sizeof(abuf), alen) == Status::Corruption);
        av.deinit();

        // Подменённый nonce отклоняется сканером банка.
        std::memcpy(auth_data, auth_pristine, sizeof(auth_data));
        auth_data[rec_off + 8u] ^= 0x01u;
        test_fix_record_crc(auth_data + rec_off);
        nvs::Store an;
        check("auth nonce tamper init", an.init(acfg) == Status::Ok);
        check("auth nonce tamper rejected",
              an.get("secret", abuf, sizeof(abuf), alen) == Status::NotFound);
        an.deinit();

        // Зашифрованный банк не принимает запись со снятым флагом шифрования.
        std::memcpy(auth_data, auth_pristine, sizeof(auth_data));
        auth_data[rec_off + 5u] &= static_cast<uint8_t>(~0x02u);
        test_fix_record_crc(auth_data + rec_off);
        nvs::Store acl;
        check("auth clear flag init", acl.init(acfg) == Status::Ok);
        check("auth clear flag rejected",
              acl.get("secret", abuf, sizeof(abuf), alen) == Status::NotFound);
        acl.deinit();
    }

    // Шифрование: ротация ключа.
    {
        static uint8_t rot_data[2u * kBank]{};
        ota::MemoryStorage rot_mem;
        rot_mem.attach(rot_data, sizeof(rot_data), false);
        uint8_t old_key[32]{};
        uint8_t new_key[32]{};
        for (uint32_t i = 0u; i < 32u; ++i) {
            old_key[i] = static_cast<uint8_t>(0x60u + i);
            new_key[i] = static_cast<uint8_t>(0x90u + i);
        }
        nvs::AesCtrHmac old_cipher(old_key);
        nvs::AesCtrHmac new_cipher(new_key);
        nvs::Config old_cfg{&rot_mem, kBank};
        old_cfg.cipher = &old_cipher;
        nvs::Config new_cfg{&rot_mem, kBank};
        new_cfg.cipher = &new_cipher;

        const char* old_token = "OLD-TOKEN";
        const char* new_token = "NEW-TOKEN";
        const char* old_blob = "OLD-BLOB-DATA";
        const char* new_blob = "NEW-BLOB-DATA";
        char rb[64]{};
        Size rlen = 0u;

        nvs::Store old_store;
        check("rotate old init", old_store.init(old_cfg) == Status::Ok);
        check("rotate old token set",
              old_store.set("token", old_token, std::strlen(old_token)) == Status::Ok);
        check("rotate old blob set",
              old_store.set("blob", old_blob, std::strlen(old_blob)) == Status::Ok);
        old_store.deinit();

        // Новый ключ не должен принимать старые записи.
        nvs::Store new_store;
        check("rotate new init", new_store.init(new_cfg) == Status::Ok);
        check("rotate old token rejected with new key",
              new_store.get("token", rb, sizeof(rb), rlen) == Status::Corruption);
        check("rotate old blob rejected with new key",
              new_store.get("blob", rb, sizeof(rb), rlen) == Status::Corruption);
        check("rotate new token set",
              new_store.set("token", new_token, std::strlen(new_token)) == Status::Ok);
        check("rotate new blob set",
              new_store.set("blob", new_blob, std::strlen(new_blob)) == Status::Ok);
        check("rotate new token value",
              new_store.get("token", rb, sizeof(rb), rlen) == Status::Ok &&
              rlen == std::strlen(new_token) &&
              std::memcmp(rb, new_token, rlen) == 0);
        check("rotate new blob value",
              new_store.get("blob", rb, sizeof(rb), rlen) == Status::Ok &&
              rlen == std::strlen(new_blob) &&
              std::memcmp(rb, new_blob, rlen) == 0);
        new_store.deinit();

        // Старый ключ не должен читать перешифрованные записи.
        nvs::Store old_again;
        check("rotate old init again", old_again.init(old_cfg) == Status::Ok);
        check("rotate old key rejects new token",
              old_again.get("token", rb, sizeof(rb), rlen) == Status::Corruption);
        check("rotate old key rejects new blob",
              old_again.get("blob", rb, sizeof(rb), rlen) == Status::Corruption);
        old_again.deinit();

        // Компакция после ротации сохраняет записи под новым ключом.
        nvs::Store rot_compact;
        check("rotate compact init", rot_compact.init(new_cfg) == Status::Ok);
        bool rot_written = true;
        for (uint32_t i = 0u; i < 200u && rot_compact.bank_seq() == 1u; ++i) {
            if (rot_compact.set("token", new_token, std::strlen(new_token)) != Status::Ok) {
                rot_written = false;
                break;
            }
        }
        check("rotate compact written", rot_written);
        check("rotate compact happened", rot_compact.bank_seq() > 1u);
        check("rotate compact token value",
              rot_compact.get("token", rb, sizeof(rb), rlen) == Status::Ok &&
              rlen == std::strlen(new_token) &&
              std::memcmp(rb, new_token, rlen) == 0);
        check("rotate compact blob value",
              rot_compact.get("blob", rb, sizeof(rb), rlen) == Status::Ok &&
              rlen == std::strlen(new_blob) &&
              std::memcmp(rb, new_blob, rlen) == 0);
        check("rotate compact plaintext absent",
              !contains_bytes(rot_data, sizeof(rot_data), new_token) &&
              !contains_bytes(rot_data, sizeof(rot_data), new_blob));
        rot_compact.deinit();

        nvs::Store rot_old_after;
        check("rotate old after compact init", rot_old_after.init(old_cfg) == Status::Ok);
        check("rotate old key rejected after compact",
              rot_old_after.get("token", rb, sizeof(rb), rlen) == Status::Corruption);
        rot_old_after.deinit();
    }

    // Совместимость: старые банки v1/v2 читаются и мигрируют в v3.
    {
        uint8_t compat_key[32]{};
        uint8_t compat_wrong_key[32]{};
        for (uint32_t i = 0u; i < sizeof(compat_key); ++i) {
            compat_key[i] = static_cast<uint8_t>(0x70u + i);
            compat_wrong_key[i] = static_cast<uint8_t>(0xB0u + i);
        }
        nvs::AesCtrHmac compat_cipher(compat_key);
        nvs::AesCtrHmac compat_wrong(compat_wrong_key);
        char cbuf[64]{};
        Size clen = 0u;
        const char* ckey = "legacy_secret";
        const char* cval = "LEGACY-SECRET-42";

        // Старая зашифрованная запись v2: старый MAC (AAD = ключ).
        {
            static uint8_t legacy_data[2u * kBank]{};
            std::memset(legacy_data, 0xFF, sizeof(legacy_data));
            ota::MemoryStorage legacy_mem;
            legacy_mem.attach(legacy_data, sizeof(legacy_data), false);
            nvs::Config lcfg{&legacy_mem, kBank};
            lcfg.cipher = &compat_cipher;
            nvs::Config lwrong_cfg{&legacy_mem, kBank};
            lwrong_cfg.cipher = &compat_wrong;
            nvs::Config lnone_cfg{&legacy_mem, kBank};
            const uint64_t nonce = test_make_nonce(1u, 0u, nvs::kBankHeaderSize);
            check("legacy v2 fixture",
                  test_write_legacy_v2_bank(legacy_data, sizeof(legacy_data), 0u,
                                            compat_key, ckey, cval, 0x02u, 1u,
                                            nonce));
            check("legacy v2 header", test_get_u32(legacy_data) == 0x4E564232u);

            nvs::Store lnone;
            check("legacy no cipher init", lnone.init(lnone_cfg) == Status::Ok);
            check("legacy no cipher rejected",
                  lnone.get(ckey, cbuf, sizeof(cbuf), clen) == Status::NotSupported);
            check("legacy no cipher no migration",
                  test_get_u32(legacy_data) == 0x4E564232u);
            lnone.deinit();

            nvs::Store lwrong;
            check("legacy wrong key init", lwrong.init(lwrong_cfg) == Status::Ok);
            check("legacy wrong key rejected",
                  lwrong.get(ckey, cbuf, sizeof(cbuf), clen) == Status::Corruption);
            check("legacy wrong key set rejected",
                  lwrong.set("new_key", "x", 1u) == Status::Corruption);
            check("legacy wrong key erase rejected",
                  lwrong.erase_key(ckey) == Status::Corruption);
            check("legacy wrong key no migration",
                  test_get_u32(legacy_data) == 0x4E564232u);
            lwrong.deinit();

            nvs::Store lup;
            check("legacy v2 upgrade init", lup.init(lcfg) == Status::Ok);
            check("legacy v2 upgraded",
                  test_get_u32(legacy_data + kBank) == nvs::kBankMagic &&
                  test_get_u16(legacy_data + kBank + 4u) == nvs::kFormatVersion);
            check("legacy v2 value",
                  lup.get(ckey, cbuf, sizeof(cbuf), clen) == Status::Ok &&
                  clen == std::strlen(cval) &&
                  std::memcmp(cbuf, cval, clen) == 0);
            check("legacy v2 active plaintext absent",
                  !contains_bytes(legacy_data + kBank, kBank, cval));
            lup.deinit();

            nvs::Store lwrong_after;
            check("legacy wrong key after upgrade init",
                  lwrong_after.init(lwrong_cfg) == Status::Ok);
            check("legacy wrong key after upgrade rejected",
                  lwrong_after.get(ckey, cbuf, sizeof(cbuf), clen) ==
                      Status::Corruption);
            lwrong_after.deinit();

            nvs::Store lpersist;
            check("legacy v3 reinit", lpersist.init(lcfg) == Status::Ok);
            check("legacy v3 value",
                  lpersist.get(ckey, cbuf, sizeof(cbuf), clen) == Status::Ok &&
                  clen == std::strlen(cval) &&
                  std::memcmp(cbuf, cval, clen) == 0);
            lpersist.deinit();
        }

        // Банк v2 после компакции старой прошивки: nonce от seq-1.
        {
            static uint8_t old_nonce_data[2u * kBank]{};
            std::memset(old_nonce_data, 0xFF, sizeof(old_nonce_data));
            ota::MemoryStorage old_nonce_mem;
            old_nonce_mem.attach(old_nonce_data, sizeof(old_nonce_data), false);
            nvs::Config ncfg{&old_nonce_mem, kBank};
            ncfg.cipher = &compat_cipher;
            const char* nkey = "compacted_old";
            const char* nval = "OLD-COMPACTED-7";
            check("legacy old-nonce fixture",
                  test_write_legacy_v2_bank(
                      old_nonce_data, sizeof(old_nonce_data), 0u, compat_key,
                      nkey, nval, 0x02u, 2u,
                      test_make_nonce(1u, 0u, nvs::kBankHeaderSize)));
            nvs::Store nstore;
            check("legacy old-nonce init", nstore.init(ncfg) == Status::Ok);
            check("legacy old-nonce value",
                  nstore.get(nkey, cbuf, sizeof(cbuf), clen) == Status::Ok &&
                  clen == std::strlen(nval) &&
                  std::memcmp(cbuf, nval, clen) == 0);
            check("legacy old-nonce migrated",
                  nstore.bank_seq() == 3u &&
                  test_get_u32(old_nonce_data + kBank) == nvs::kBankMagic);
            nstore.deinit();
        }

        // Банк v2 после компакции до B3: флаг шифрования потерян, значение открыто.
        {
            static uint8_t plain_legacy_data[2u * kBank]{};
            std::memset(plain_legacy_data, 0xFF, sizeof(plain_legacy_data));
            ota::MemoryStorage plain_legacy_mem;
            plain_legacy_mem.attach(plain_legacy_data, sizeof(plain_legacy_data), false);
            nvs::Config pcfg{&plain_legacy_mem, kBank};
            pcfg.cipher = &compat_cipher;
            nvs::Config pwrong_cfg{&plain_legacy_mem, kBank};
            pwrong_cfg.cipher = &compat_wrong;
            const char* pkey = "legacy_plain";
            const char* pval = "LEGACY-PLAIN-7";
            check("legacy plain fixture",
                  test_write_legacy_v2_bank(
                      plain_legacy_data, sizeof(plain_legacy_data), 0u,
                      compat_key, pkey, pval, 0u, 2u,
                      test_make_nonce(1u, 0u, nvs::kBankHeaderSize)));
            nvs::Store pstore;
            check("legacy plain init", pstore.init(pcfg) == Status::Ok);
            check("legacy plain value",
                  pstore.get(pkey, cbuf, sizeof(cbuf), clen) == Status::Ok &&
                  clen == std::strlen(pval) &&
                  std::memcmp(cbuf, pval, clen) == 0);
            check("legacy plain upgraded",
                  test_get_u32(plain_legacy_data + kBank) == nvs::kBankMagic &&
                  test_get_u16(plain_legacy_data + kBank + 4u) ==
                      nvs::kFormatVersion);
            check("legacy plain active plaintext absent",
                  !contains_bytes(plain_legacy_data + kBank, kBank, pval));
            pstore.deinit();

            nvs::Store pwrong;
            check("legacy plain wrong key init", pwrong.init(pwrong_cfg) == Status::Ok);
            check("legacy plain wrong key rejected",
                  pwrong.get(pkey, cbuf, sizeof(cbuf), clen) == Status::Corruption);
            pwrong.deinit();
        }

        // Банк v1 по-прежнему читается и переписывается в текущий формат.
        {
            static uint8_t v1_data[2u * kBank]{};
            std::memset(v1_data, 0xFF, sizeof(v1_data));
            ota::MemoryStorage v1_mem;
            v1_mem.attach(v1_data, sizeof(v1_data), false);
            nvs::Config v1cfg{&v1_mem, kBank};
            const char* v1key = "legacy_v1";
            const char* v1val = "OLD-V1-VALUE";
            check("legacy v1 fixture",
                  test_write_legacy_v1_bank(v1_data, sizeof(v1_data), 0u, 1u,
                                            v1key, v1val));
            nvs::Store v1store;
            check("legacy v1 init", v1store.init(v1cfg) == Status::Ok);
            check("legacy v1 value",
                  v1store.get(v1key, cbuf, sizeof(cbuf), clen) == Status::Ok &&
                  clen == std::strlen(v1val) &&
                  std::memcmp(cbuf, v1val, clen) == 0);
            check("legacy v1 migrated",
                  v1store.bank_seq() == 2u &&
                  test_get_u32(v1_data + kBank) == nvs::kBankMagic &&
                  test_get_u16(v1_data + kBank + 4u) == nvs::kFormatVersion);
            v1store.deinit();
        }
    }

    // Откат на прошивку с NVS v2: миграция v3 односторонняя. Сразу после
    // миграции старый банк NVB2 ещё лежит рядом (старая прошивка может его
    // прочитать), но первая же компакция v3 затирает его. После этого старый
    // init видит два незнакомых NVB3-банка и форматирует NVS — Wi-Fi и
    // настройки теряются. Тест фиксирует это поведение.
    {
        static uint8_t down_data[2u * kBank]{};
        std::memset(down_data, 0xFF, sizeof(down_data));
        ota::MemoryStorage down_mem;
        down_mem.attach(down_data, sizeof(down_data), false);
        uint8_t dkey[32]{};
        for (uint32_t i = 0u; i < sizeof(dkey); ++i) dkey[i] = static_cast<uint8_t>(0x40u + i);
        nvs::AesCtrHmac dcipher(dkey);
        nvs::Config dcfg{&down_mem, kBank};
        dcfg.cipher = &dcipher;
        const char* dk = "rollback_key";
        const char* dv = "ROLLBACK-VAL";
        check("rollback v2 fixture",
              test_write_legacy_v2_bank(down_data, sizeof(down_data), 0u, dkey,
                                        dk, dv, 0x02u, 1u,
                                        test_make_nonce(1u, 0u, nvs::kBankHeaderSize)));
        nvs::Store ds;
        check("rollback init", ds.init(dcfg) == Status::Ok);
        check("rollback v3 bank written",
              test_get_u32(down_data + kBank) == nvs::kBankMagic &&
              test_get_u16(down_data + kBank + 4u) == nvs::kFormatVersion);
        check("rollback old v2 bank survives migration",
              test_get_u32(down_data) == 0x4E564232u);

        bool compacted = false;
        for (uint32_t i = 0u; i < 200u; ++i) {
            if (ds.set(dk, dv, std::strlen(dv)) != Status::Ok) break;
            if (ds.bank_seq() > 2u) { compacted = true; break; }
        }
        check("rollback v3 compaction happened", compacted);
        check("rollback old v2 bank overwritten",
              test_get_u32(down_data) == nvs::kBankMagic &&
              test_get_u16(down_data + 4u) == nvs::kFormatVersion);

        // Старый (v2) init распознаёт только NVB1/NVB2; NVB3 для него невалиден.
        bool old_v2_readable = false;
        for (uint32_t b = 0u; b < 2u; ++b) {
            const uint8_t* hdr = down_data + b * kBank;
            if (test_get_u32(hdr) == 0x4E564232u &&
                test_get_u16(hdr + 4u) == 2u) {
                old_v2_readable = true;
            }
        }
        check("rollback old v2 firmware would format NVS", !old_v2_readable);
        ds.deinit();
    }

    // format() не переиспользует nonce: seq банка продолжает расти, и запись
    // на той же позиции с тем же ключом шифруется другим потоком.
    {
        static uint8_t fmt_data[2u * kBank]{};
        ota::MemoryStorage fmt_mem;
        fmt_mem.attach(fmt_data, sizeof(fmt_data), false);
        uint8_t fkey[32]{};
        for (uint32_t i = 0u; i < sizeof(fkey); ++i) fkey[i] = static_cast<uint8_t>(0x90u + i);
        nvs::AesCtrHmac fmt_cipher(fkey);
        nvs::Config fcfg{&fmt_mem, kBank};
        fcfg.cipher = &fmt_cipher;
        nvs::Store fstore;
        check("format init", fstore.init(fcfg) == Status::Ok);
        check("format set before", fstore.set("token", "SAME-VALUE", 10u) == Status::Ok);
        const uint32_t seq_before = fstore.bank_seq();
        const uint64_t nonce_before =
            uint64_t(test_get_u32(fmt_data + nvs::kBankHeaderSize + 8u)) |
            (uint64_t(test_get_u32(fmt_data + nvs::kBankHeaderSize + 12u)) << 32u);
        check("format nonce before", nonce_before ==
                  test_make_nonce(seq_before, 0u, nvs::kBankHeaderSize));

        check("format ok", fstore.format() == Status::Ok);
        check("format seq advanced", fstore.bank_seq() == seq_before + 1u);
        check("format empty", !fstore.contains("token"));
        check("format set after", fstore.set("token", "SAME-VALUE", 10u) == Status::Ok);

        uint32_t active_bank = 0u;
        uint32_t active_seq = 0u;
        for (uint32_t b = 0u; b < 2u; ++b) {
            const uint8_t* hdr = fmt_data + b * kBank;
            if (test_get_u32(hdr) == nvs::kBankMagic) {
                active_bank = b;
                active_seq = test_get_u32(hdr + 8u);
            }
        }
        const uint32_t rec_pos = active_bank * kBank + nvs::kBankHeaderSize;
        const uint64_t nonce_after = test_make_nonce(active_seq, active_bank, rec_pos);
        const uint64_t stored_nonce =
            uint64_t(test_get_u32(fmt_data + active_bank * kBank +
                                  nvs::kBankHeaderSize + 8u)) |
            (uint64_t(test_get_u32(fmt_data + active_bank * kBank +
                                   nvs::kBankHeaderSize + 12u)) << 32u);
        check("format nonce record", stored_nonce == nonce_after);
        check("format nonce not reused", nonce_after != nonce_before);
        char fbuf[16]{};
        Size flen = 0u;
        check("format value after", fstore.get("token", fbuf, sizeof(fbuf), flen) == Status::Ok &&
                                    flen == 10u &&
                                    std::memcmp(fbuf, "SAME-VALUE", 10u) == 0);
        fstore.deinit();
        nvs::Store freopen;
        check("format reopen", freopen.init(fcfg) == Status::Ok);
        check("format reopen value", freopen.get("token", fbuf, sizeof(fbuf), flen) == Status::Ok &&
                                     flen == 10u);
        freopen.deinit();
    }

    // InternalFlashStorage: тот же путь, что у board::nvs().
    {
        ota::InternalFlashStorage intflash(120u * 1024u, 8u * 1024u);
        nvs::Store flash_store;
        check("internal flash init", flash_store.init({&intflash, 4096u}) == Status::Ok);
        check("internal flash set", flash_store.set("cfg", "value", 5u) == Status::Ok);
        char fb[16]{};
        Size fl = 0u;
        check("internal flash get", flash_store.get("cfg", fb, sizeof(fb), fl) == Status::Ok &&
                                    fl == 5u && std::memcmp(fb, "value", 5u) == 0);
        flash_store.deinit();

        nvs::Store flash_again;
        check("internal flash reinit", flash_again.init({&intflash, 4096u}) == Status::Ok);
        check("internal flash persists", flash_again.contains("cfg"));
        flash_again.deinit();
    }

    // FlashSectorStorage (F4: два 16-КБ банка в отдельных секторах).
    {
        nvs::FlashSectorStorage sector{0u, 32u * 1024u, 16u * 1024u};
        nvs::Store s;
        check("sector init", s.init({&sector, 16u * 1024u}) == Status::Ok);
        check("sector set", s.set("f4", "nvs", 3u) == Status::Ok);
        char b[8]{};
        Size n = 0u;
        check("sector get", s.get("f4", b, sizeof(b), n) == Status::Ok &&
                            n == 3u && std::memcmp(b, "nvs", 3u) == 0);
        s.deinit();
        nvs::Store s2;
        check("sector reinit", s2.init({&sector, 16u * 1024u}) == Status::Ok);
        check("sector persists", s2.contains("f4"));
        s2.deinit();
    }

    // Провал init() после успешного begin() обязан отпустить носитель.
    {
        uint8_t track_mem[2u * kBank]{};
        ota::MemoryStorage inner;
        inner.attach(track_mem, sizeof(track_mem), false);
        TrackStorage track(inner);
        nvs::Store bad;
        check("failed init: too large bank rejected",
              bad.init({&track, 6000u}) == Status::InvalidArg);
        check("failed init: storage begin called", track.begins() == 1u);
        check("failed init: storage end called", track.ends() == 1u);
        check("failed init: no keys visible", bad.key_count() == 0u);
        // Успешный init()/deinit() — ровно один begin и один end на цикл.
        nvs::Store good;
        check("good init", good.init({&track, kBank}) == Status::Ok);
        check("good init: begin/end balanced", track.begins() == 2u && track.ends() == 1u);
        good.deinit();
        check("good deinit: end called", track.ends() == 2u);
    }

    // CA-бандл поверх штатной NVS: значение ограничено kMaxValueLen (512),
    // поэтому большой bundle сохраняется кусками с CRC-заголовком.
    {
        static uint8_t ca_mem[2u * kBank]{};
        ota::MemoryStorage ca_storage;
        ca_storage.attach(ca_mem, sizeof(ca_mem), false);
        nvs::Store ca_nvs;
        check("CA NVS init", ca_nvs.init({&ca_storage, kBank}) == Status::Ok);
        nvs::HalNvs hal;
        hal.bind(&ca_nvs);

        // Короткий DER по-прежнему пишется одним значением (старый формат).
        const uint8_t one[] = {0x30, 0x03, 1, 2, 3};
        net::CaStore small;
        check("CA small add", small.add(1u, one, sizeof(one)) == Status::Ok);
        check("CA small save", small.save(hal) == Status::Ok);
        uint8_t raw[16]{};
        Size raw_len = 0u;
        check("CA small stays single value",
              ca_nvs.get("tls_ca", raw, sizeof(raw), raw_len) == Status::Ok &&
              raw_len == sizeof(one) && std::memcmp(raw, one, sizeof(one)) == 0);
        net::CaStore small_loaded;
        check("CA small load",
              small_loaded.load(hal) == Status::Ok &&
              small_loaded.bundle_len() == sizeof(one));

        // Два сертификата по 1100 байт: bundle 2200 > kMaxValueLen.
        uint8_t cert1[1100]{};
        uint8_t cert2[1100]{};
        cert1[0] = 0x30; cert1[1] = 0x82; cert1[2] = 0x04; cert1[3] = 0x48;
        cert2[0] = 0x30; cert2[1] = 0x82; cert2[2] = 0x04; cert2[3] = 0x48;
        for (Size i = 4u; i < sizeof(cert1); ++i) {
            cert1[i] = static_cast<uint8_t>(i);
            cert2[i] = static_cast<uint8_t>(i * 3u);
        }
        net::CaStore large;
        check("CA large add 1", large.add(1u, cert1, sizeof(cert1)) == Status::Ok);
        check("CA large add 2", large.add(2u, cert2, sizeof(cert2)) == Status::Ok);
        check("CA large save over NVS value limit", large.save(hal) == Status::Ok);
        uint8_t hdr[16]{};
        Size hdr_len = 0u;
        check("CA large primary is chunk header",
              ca_nvs.get("tls_ca", hdr, sizeof(hdr), hdr_len) == Status::Ok &&
              hdr_len == sizeof(hdr) && hdr[0] == 'C' && hdr[1] == 'A' &&
              hdr[2] == 'B' && hdr[3] == '1');
        net::CaStore large_loaded;
        check("CA large load full bundle",
              large_loaded.load(hal) == Status::Ok &&
              large_loaded.count() == 2u &&
              large_loaded.bundle_len() == sizeof(cert1) + sizeof(cert2) &&
              std::memcmp(large_loaded.bundle(), cert1, sizeof(cert1)) == 0 &&
              std::memcmp(large_loaded.bundle() + sizeof(cert1), cert2,
                          sizeof(cert2)) == 0);
        ca_nvs.deinit();

        // После перезагрузки куски и заголовок читаются с носителя.
        nvs::Store ca_nvs2;
        check("CA NVS reopen", ca_nvs2.init({&ca_storage, kBank}) == Status::Ok);
        hal.bind(&ca_nvs2);
        net::CaStore reopened;
        check("CA persists across reopen",
              reopened.load(hal) == Status::Ok && reopened.count() == 2u &&
              reopened.bundle_len() == sizeof(cert1) + sizeof(cert2));
        uint8_t chunk[512]{};
        Size chunk_len = 0u;
        check("CA chunk present",
              ca_nvs2.get("tls_ca_1", chunk, sizeof(chunk), chunk_len) == Status::Ok &&
              chunk_len == 512u);
        chunk[100] ^= 0xFFu;
        check("CA chunk corrupt write",
              ca_nvs2.set("tls_ca_1", chunk, chunk_len) == Status::Ok);
        net::CaStore bad;
        check("CA load rejects corrupted chunk",
              bad.load(hal) == Status::Corruption && bad.count() == 0u &&
              bad.bundle_len() == 0u);
        ca_nvs2.deinit();
    }

    std::printf("%d/%d проверок пройдено%s\n", g_total - g_failed, g_total,
                g_failed == 0 ? " — все тесты пройдены" : " — ЕСТЬ ОШИБКИ");
    return g_failed == 0 ? 0 : 1;
}
