#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
build="${1:-$root/.build/coverage}"
cmake -S "$root" -B "$build" -DMCU_TARGET=mock -DCMAKE_BUILD_TYPE=Debug \
      -DMCFRAME_COVERAGE=ON -DMCFRAME_SANITIZE=OFF
cmake --build "$build" --parallel
ctest --test-dir "$build" --timeout 120 --output-on-failure
if ! command -v gcovr >/dev/null; then
    echo "gcovr не установлен: pip install gcovr или sudo apt-get install gcovr" >&2
    exit 1
fi
# Базовый замер на mock Debug — около 67% строк. Порог 60% оставляет запас
# на различия версий gcc/gcovr, но не даёт покрытию тихо провалиться.
min_line="${MCFRAME_COVERAGE_MIN:-60}"
gcovr --root "$root" --object-directory "$build" \
      --exclude 'tests/.*' --exclude '.*/tests/.*' \
      --fail-under-line "$min_line" --print-summary
