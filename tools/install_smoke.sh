#!/usr/bin/env bash
# Проверка SDK: собрать mock-библиотеку, установить её во временный prefix
# и скомпилировать крошечный внешний проект через find_package(MCFrame CONFIG).
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
work="${1:-$root/.build/install-smoke}"
src="$work/project"
prefix="$work/prefix"
consumer="$work/consumer"

rm -rf "$work"
cmake -S "$root" -B "$src" -DMCU_TARGET=mock -DCMAKE_BUILD_TYPE=Debug \
      -DBUILD_TESTING=OFF -DMCFRAME_SANITIZE=OFF
cmake --build "$src" --target MCFrame -j"${JOBS:-2}"
cmake --install "$src" --prefix "$prefix"

mkdir -p "$consumer"
cat > "$consumer/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.20)
project(mcframe_consumer CXX)
find_package(MCFrame CONFIG REQUIRED)
add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE MCFrame::MCFrame)
EOF
cat > "$consumer/main.cpp" <<'EOF'
#include "board.hpp"
#include "os/common.hpp"
#include "os/fs/littlefs.hpp"
#include "os/log/log.hpp"

int main() {
    embed::log::clear();
    return embed::log::pending() == 0u ? 0 : 1;
}
EOF

cmake -S "$consumer" -B "$consumer/build" -DCMAKE_PREFIX_PATH="$prefix" \
      -DCMAKE_BUILD_TYPE=Debug
cmake --build "$consumer/build" -j"${JOBS:-2}"
"$consumer/build/consumer"
echo "install smoke OK"
