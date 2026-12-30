// tests/test_build_config.cpp
// ---------------------------------------------------------------------------
// Опции CMake должны действительно попадать в скомпилированный код.
//
// Ожидаемые значения приходят из CMake отдельными макросами
// MCFRAME_EXPECTED_*, а не из тех же MCFRAME_* определений: иначе
// дублирующий -D из toolchain-файла (раньше mock жёстко задавал
// MCFRAME_MAX_CORES=2) не был бы замечен — сравнивать было бы не с чем.
// ---------------------------------------------------------------------------
#include <cstdint>

#include "os/config/os_config.hpp"

#include <cstdio>

#ifndef MCFRAME_EXPECTED_MAX_CORES
#error "MCFRAME_EXPECTED_MAX_CORES должен задаваться из CMake"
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
    static_assert(embed::config::kMaxCores ==
                      static_cast<uint32_t>(MCFRAME_EXPECTED_MAX_CORES),
                  "MCFRAME_MAX_CORES в сборке не совпал с опцией CMake");

    std::printf("=== build options ===\n");
    expect("MCFRAME_MAX_CORES", embed::config::kMaxCores,
           static_cast<uint32_t>(MCFRAME_EXPECTED_MAX_CORES));

    return g_failed == 0 ? 0 : 1;
}
