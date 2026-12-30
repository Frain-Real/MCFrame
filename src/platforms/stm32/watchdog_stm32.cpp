// platforms/stm32/watchdog_stm32.cpp
// IWDG STM32F103, причина сброса и отметки в BKP. Регистры только через
// stm32_regs.hpp — файл собирается и для хостовой модели (tests/host), где
// проверяется последовательность IWDG_KR/IWDG_SR (запись PR/RLR только после
// 0x5555, применения — после снятия PVU/RVU).
#include "watchdog_stm32.hpp"

namespace embed::stm32::watchdog {

namespace {

// Ключи IWDG_KR (RM0008 §17.4.1).
constexpr uint32_t kKeyReload   = 0x0000AAAAu;   // перезагрузить счётчик
constexpr uint32_t kKeyEnable   = 0x00005555u;   // разрешить запись PR/RLR
constexpr uint32_t kKeyStart    = 0x0000CCCCu;   // запустить таймер

constexpr uint32_t kLsiHzTypical = 40000u;
// Для расчёта таймаута берём максимум: срок — гарантированный минимум.
constexpr uint32_t kLsiHzMax     = 60000u;

// Предделители IWDG: 4, 8, 16, 32, 64, 128, 256 (PR = 0..6).
constexpr uint32_t kPrescalerCount = 7u;
constexpr uint32_t kReloadMax      = 0x0FFFu;   // RLR 12-битный

// Ждать снятия флагов вечно нельзя: при отказе IWDG нужен отказ, а не стоп.
constexpr uint32_t kSpinLimit = 0x000FFFFFu;

bool spin_until_flags_clear() noexcept {
    for (uint32_t i = 0u; i < kSpinLimit; ++i) {
        if ((IWDG->SR & (IWDG_SR_PVU | IWDG_SR_RVU)) == 0u) return true;
    }
    return false;
}

uint32_t g_timeout_ms = 0u;
uint32_t g_kicks      = 0u;
bool     g_running    = false;
bool     g_start_failed = false;

// Без DBP запись в BKP игнорируется.
void enable_backup_access() noexcept {
    RCC->APB1ENR |= RCC_APB1ENR_PWREN | RCC_APB1ENR_BKPEN;
    PWR->CR      |= PWR_CR_DBP;
}

// Записать BKP_DR1..DR10 (medium density). Развёрнутый switch, а не арифметика
// по указателю: поля CMSIS разделены половиной слова, а на хостовой модели
// регистры — прокси с побочными эффектами.
bool note_write_reg(uint32_t index, uint16_t value) noexcept {
    switch (index) {
        case 0u: BKP->DR1  = value; return true;
        case 1u: BKP->DR2  = value; return true;
        case 2u: BKP->DR3  = value; return true;
        case 3u: BKP->DR4  = value; return true;
        case 4u: BKP->DR5  = value; return true;
        case 5u: BKP->DR6  = value; return true;
        case 6u: BKP->DR7  = value; return true;
        case 7u: BKP->DR8  = value; return true;
        case 8u: BKP->DR9  = value; return true;
        case 9u: BKP->DR10 = value; return true;
        default: return false;
    }
}

uint16_t note_read_reg(uint32_t index) noexcept {
    switch (index) {
        case 0u: return static_cast<uint16_t>(BKP->DR1);
        case 1u: return static_cast<uint16_t>(BKP->DR2);
        case 2u: return static_cast<uint16_t>(BKP->DR3);
        case 3u: return static_cast<uint16_t>(BKP->DR4);
        case 4u: return static_cast<uint16_t>(BKP->DR5);
        case 5u: return static_cast<uint16_t>(BKP->DR6);
        case 6u: return static_cast<uint16_t>(BKP->DR7);
        case 7u: return static_cast<uint16_t>(BKP->DR8);
        case 8u: return static_cast<uint16_t>(BKP->DR9);
        case 9u: return static_cast<uint16_t>(BKP->DR10);
        default: return 0u;
    }
}

} // namespace

uint32_t caps() noexcept {
    return static_cast<uint32_t>(platform::WatchdogCaps::Hardware) |
           static_cast<uint32_t>(platform::WatchdogCaps::ResetCause) |
           static_cast<uint32_t>(platform::WatchdogCaps::BackupNote);
    // Stoppable не заявляем: IWDG не останавливается.
}

uint32_t closest_timeout_ms(uint32_t requested_ms) noexcept {
    if (requested_ms == 0u) return 0u;

    // Таймаут IWDG = (4 × 2^PR × RLR) / f_LSI. Первый предделитель, дающий
    // RLR в 12 бит, даёт лучшее разрешение.
    for (uint32_t pr = 0u; pr < kPrescalerCount; ++pr) {
        const uint64_t divider = 4ull << pr;                       // 4 × 2^PR
        // RLR = ceil(requested_ms × f_LSI / (1000 × divider))
        const uint64_t num = static_cast<uint64_t>(requested_ms) * kLsiHzMax;
        const uint64_t den = 1000ull * divider;
        const uint64_t rlr = (num + den - 1ull) / den;
        if (rlr == 0ull) continue;
        if (rlr > kReloadMax) continue;                            // не влезает в RLR

        // Фактический таймаут по максимальной частоте — гарантированный минимум.
        const uint64_t actual = (den * rlr) / kLsiHzMax;
        const uint64_t rounded = (actual == 0ull) ? 1ull : actual;
        return static_cast<uint32_t>(rounded);
    }

    // Больше ~17.5 с (при 60 кГц) IWDG не умеет.
    return 0u;
}

bool start(uint32_t timeout_ms) noexcept {
    if (g_running) return true;               // уже запущен
    if (timeout_ms == 0u) return false;

    // LSI включаем сами и ждём готовности до запуска: иначе первые такты IWDG
    // пойдут от нестабильного генератора.
    RCC->CSR |= RCC_CSR_LSION;
    bool lsi_ready = false;
    for (uint32_t i = 0u; i < kSpinLimit; ++i) {
        if ((RCC->CSR & RCC_CSR_LSIRDY) != 0u) { lsi_ready = true; break; }
    }
    if (!lsi_ready) { g_start_failed = true; return false; }
    (void)enable_backup_access();

    // Последовательность RM0008 §17.3.2.
    // Запуск: таймер считает по умолчанию (PR=0, RLR=4095), давая время на настройку.
    IWDG->KR = kKeyStart;
    g_running = true;                          // необратимо — отмечаем сразу

    IWDG->KR = kKeyEnable;

    if (!spin_until_flags_clear()) { g_start_failed = true; return false; }

    // Повторяем расчёт closest_timeout_ms(), чтобы получить пару (PR, RLR).
    uint32_t chosen_pr = 0u, chosen_rlr = 0u;
    for (uint32_t pr = 0u; pr < kPrescalerCount; ++pr) {
        const uint64_t divider = 4ull << pr;
        const uint64_t num = static_cast<uint64_t>(timeout_ms) * kLsiHzMax;
        const uint64_t den = 1000ull * divider;
        const uint64_t rlr = (num + den - 1ull) / den;
        if (rlr == 0ull || rlr > kReloadMax) continue;
        chosen_pr  = pr;
        chosen_rlr = static_cast<uint32_t>(rlr);
        break;
    }
    if (chosen_rlr == 0u) { g_start_failed = true; return false; }

    IWDG->PR  = chosen_pr;
    if (!spin_until_flags_clear()) { g_start_failed = true; return false; }
    IWDG->RLR = chosen_rlr;
    if (!spin_until_flags_clear()) { g_start_failed = true; return false; }

    IWDG->KR = kKeyReload;
    ++g_kicks;
    g_timeout_ms = timeout_ms;
    return true;
}

void kick() noexcept {
    IWDG->KR = kKeyReload;
    ++g_kicks;
}

bool stop() noexcept {
    // IWDG можно обнулить, но не выключить.
    return false;
}

bool note_write(uint32_t index, uint16_t value) noexcept {
    if (index >= kNoteRegs) return false;
    // Без доступа к резервной области запись молча теряется.
    (void)enable_backup_access();
    return note_write_reg(index, value);
}

uint16_t note_read(uint32_t index) noexcept {
    if (index >= kNoteRegs) return 0u;
    // Чтение тоже требует включённых PWR/BKP: иначе вернётся 0.
    (void)enable_backup_access();
    return note_read_reg(index);
}

uint32_t read_reset_cause() noexcept {
    const uint32_t csr = RCC->CSR;
    uint32_t cause = 0u;

    if ((csr & RCC_CSR_PORRSTF)  != 0u) cause |= static_cast<uint32_t>(platform::ResetCause::PowerOn);
    if ((csr & RCC_CSR_PINRSTF)  != 0u) cause |= static_cast<uint32_t>(platform::ResetCause::Pin);
    if ((csr & RCC_CSR_SFTRSTF)  != 0u) cause |= static_cast<uint32_t>(platform::ResetCause::Software);
    if ((csr & RCC_CSR_IWDGRSTF) != 0u) cause |= static_cast<uint32_t>(platform::ResetCause::IndependentWatchdog);
    if ((csr & RCC_CSR_WWDGRSTF) != 0u) cause |= static_cast<uint32_t>(platform::ResetCause::WindowWatchdog);
    if ((csr & RCC_CSR_LPWRRSTF) != 0u) cause |= static_cast<uint32_t>(platform::ResetCause::LowPower);

    // Флаги снимаются записью RMVF, иначе следующий сброс унаследует старую
    // причину. Читаем один раз (Service::init).
    RCC->CSR |= RCC_CSR_RMVF;
    return cause;
}

uint32_t kicks() noexcept { return g_kicks; }
uint32_t timeout_ms() noexcept { return g_timeout_ms; }
bool     running() noexcept { return g_running; }
bool     last_start_failed() noexcept { return g_start_failed; }

} // namespace embed::stm32::watchdog
