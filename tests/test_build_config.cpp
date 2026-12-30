// tests/test_build_config.cpp
// ---------------------------------------------------------------------------
// Опции CMake должны действительно попадать в скомпилированный код.
//
// Ожидаемые значения приходят из CMake отдельными макросами
// MCFRAME_EXPECTED_*, а не из тех же MCFRAME_* определений: иначе
// дублирующий -D из toolchain-файла (раньше mock жёстко задавал
// собственное значение) не был бы замечен — сравнивать было бы не с чем.
// MCFRAME_MAX_CORES > 1 запрещён на этапе configure, поэтому SMP-проверок
// здесь нет: допустимо только одно ядро.
// ---------------------------------------------------------------------------
#include <cstdint>

#include "os/config/os_config.hpp"
#include "os/core/memory/memory_manager.hpp"
#include "os/nvs/nvs.hpp"

#include <cstdio>

#ifndef MCFRAME_EXPECTED_MAX_CORES
#error "MCFRAME_EXPECTED_MAX_CORES должен задаваться из CMake"
#endif
#ifndef MCFRAME_EXPECTED_MAX_PRIORITIES
#error "MCFRAME_EXPECTED_MAX_PRIORITIES должен задаваться из CMake"
#endif
#ifndef MCFRAME_EXPECTED_MAX_TASKS
#error "MCFRAME_EXPECTED_MAX_TASKS должен задаваться из CMake"
#endif
#ifndef MCFRAME_EXPECTED_NVS_VALUE_MAX
#error "MCFRAME_EXPECTED_NVS_VALUE_MAX должен задаваться из CMake"
#endif
#ifndef MCFRAME_EXPECTED_NVS_MAX_KEYS
#error "MCFRAME_EXPECTED_NVS_MAX_KEYS должен задаваться из CMake"
#endif

namespace {

int g_failed = 0;

void expect(const char* name, uint32_t actual, uint32_t expected) {
    const bool ok = actual == expected;
    if (!ok) ++g_failed;
    std::printf("%s: actual=%u expected=%u (%s)\n", name,
                static_cast<unsigned>(actual), static_cast<unsigned>(expected),
                ok ? "OK" : "FAIL");
}

} // namespace

int main() {
    static_assert(embed::config::kMaxCores == 1u,
                  "SMP-планировщик не поддерживается: допустимо только 1 ядро");
    static_assert(embed::config::kMaxCores ==
                      static_cast<uint32_t>(MCFRAME_EXPECTED_MAX_CORES),
                  "MCFRAME_MAX_CORES в сборке не совпал с опцией CMake");
    static_assert(embed::config::kMaxPriority ==
                      static_cast<uint32_t>(MCFRAME_EXPECTED_MAX_PRIORITIES),
                  "MCFRAME_MAX_PRIORITIES в сборке не совпал с опцией CMake");
    static_assert(embed::kMaxTrackedTasks ==
                      static_cast<uint32_t>(MCFRAME_EXPECTED_MAX_TASKS),
                  "MCFRAME_MAX_TASKS в сборке не совпал с опцией CMake");
    static_assert(embed::nvs::kMaxValueLen ==
                      static_cast<uint32_t>(MCFRAME_EXPECTED_NVS_VALUE_MAX),
                  "MCFRAME_NVS_VALUE_MAX в сборке не совпал с опцией CMake");
    static_assert(embed::nvs::kMaxKeys ==
                      static_cast<uint32_t>(MCFRAME_EXPECTED_NVS_MAX_KEYS),
                  "MCFRAME_NVS_MAX_KEYS в сборке не совпал с опцией CMake");

    std::printf("=== build options ===\n");
    expect("MCFRAME_MAX_CORES", embed::config::kMaxCores,
           static_cast<uint32_t>(MCFRAME_EXPECTED_MAX_CORES));
    expect("MCFRAME_MAX_PRIORITIES", embed::config::kMaxPriority,
           static_cast<uint32_t>(MCFRAME_EXPECTED_MAX_PRIORITIES));
    expect("MCFRAME_MAX_TASKS", embed::kMaxTrackedTasks,
           static_cast<uint32_t>(MCFRAME_EXPECTED_MAX_TASKS));
    expect("MCFRAME_NVS_VALUE_MAX", embed::nvs::kMaxValueLen,
           static_cast<uint32_t>(MCFRAME_EXPECTED_NVS_VALUE_MAX));
    expect("MCFRAME_NVS_MAX_KEYS", embed::nvs::kMaxKeys,
           static_cast<uint32_t>(MCFRAME_EXPECTED_NVS_MAX_KEYS));

    return g_failed == 0 ? 0 : 1;
}
