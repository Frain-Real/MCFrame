#!/usr/bin/env bash
# Сборка MCFrame.
#
#   ./build.sh                 # mock (ПК), конфигурация Debug
#   ./build.sh stm32           # прошивка STM32F103
#   ./build.sh stm32f4         # STM32F407, Phase 3 (self-test phase2/phase3)
#   ./build.sh stm32g4         # STM32G431, Phase 3 (self-test phase2/phase3)
#   ./build.sh esp32c3         # ESP32-C3, Phase 7 stub (нужен ESP-IDF toolchain)
#   ./build.sh mock Release    # mock, конфигурация Release
#   ./build.sh mock Debug -DMCFRAME_SANITIZE=ON   # host-тесты с ASan/UBSan
#
# Третий и последующие аргументы уходят в cmake как есть:
#   ./build.sh stm32 Release -DMCFRAME_LTO=OFF
#   ./build.sh stm32 Release -DMCFRAME_STM32_DEEP_SLEEP=ON
#
# Схема с загрузчиком (см. README, «Загрузчик»):
#   ./build.sh stm32 Release -DMCFRAME_IMAGE=slot   # приложение в слоте A
# собирает ДВА образа: bootloader_fw (с 0x08000000) и example_fw (по адресу
# слота). Раскладка слотов задаётся тут же:
#   F1 slot: -DMCFRAME_FLASH_BOOT_SIZE=20K -DMCFRAME_FLASH_SLOT_SIZE=52K
# Приложение, не влезающее в слот, — ошибка линковки, а не «странное»
# поведение на устройстве.
#
# Прежде здесь был `cmake ..` без выбора платформы и без проброса флагов,
# из-за чего собрать прошивку этим скриптом было нельзя.
#
# LTO (межмодульная оптимизация): по умолчанию режим AUTO — включён для
# Release/RelWithDebInfo/MinSizeRel и для stm32/stm32g4 (включая Debug:
# загрузчик F1/G4 иначе не влезает), для остальных Debug выключен
# (см. cmake/mcu_flags.cmake и README, «LTO»).
# Явно: -DMCFRAME_LTO=ON|OFF|AUTO
set -euo pipefail

# Корень репозитория — по пути к скрипту, а не по текущему каталогу:
# ./build.sh должен работать и при вызове из другого места.
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
cd -- "${SCRIPT_DIR}"

TARGET="${1:-mock}"
BUILD_TYPE="${2:-Debug}"
EXTRA_CMAKE_ARGS=("${@:3}")
BUILD_DIR=".build/${TARGET}"
TOOLCHAIN="${SCRIPT_DIR}/cmake/toolchain-${TARGET}.cmake"

if [[ ! -f "${TOOLCHAIN}" ]]; then
    echo "Неизвестная платформа: ${TARGET}" >&2
    echo "Доступны: mock, stm32, stm32f4, stm32g4, esp32c3" >&2
    exit 1
fi

# Режим LTO: повторяем логику mcu_flags.cmake, чтобы проверять gcc-ar и
# давать верные подсказки. Явный -DMCFRAME_LTO имеет приоритет над AUTO.
LTO_MODE="AUTO"
for arg in ${EXTRA_CMAKE_ARGS[@]+"${EXTRA_CMAKE_ARGS[@]}"}; do
    case "${arg}" in
        -DMCFRAME_LTO=*|-DMCFRAME_LTO:STRING=*)
            lto_arg="${arg#*=}"
            case "${lto_arg}" in
                ON|on|1) LTO_MODE="ON" ;;
                OFF|off|0) LTO_MODE="OFF" ;;
                AUTO|auto) LTO_MODE="AUTO" ;;
            esac
            ;;
    esac
done

# Схема образа для первого запуска (после сборки она берётся из кэша CMake).
IMAGE_REQUESTED="flat"
for arg in ${EXTRA_CMAKE_ARGS[@]+"${EXTRA_CMAKE_ARGS[@]}"}; do
    case "${arg}" in
        -DMCFRAME_IMAGE=*|-DMCFRAME_IMAGE:STRING=*) IMAGE_REQUESTED="${arg#*=}" ;;
    esac
done

# Нужен ли LTO для ARM-цели при текущих TARGET/BUILD_TYPE.
lto_enabled_for_arm() {
    case "${LTO_MODE}" in
        ON) return 0 ;;
        OFF) return 1 ;;
    esac
    case "${BUILD_TYPE}" in
        Release|RelWithDebInfo|MinSizeRel) return 0 ;;
    esac
    case "${TARGET}" in
        stm32|stm32g4) return 0 ;;
    esac
    return 1
}

if [[ "${TARGET}" == "esp32c3" ]]; then
    # C3 в матрице — Phase 7. При отсутствии RISC-V toolchain CMake возьмёт
    # host-компилятор только для регистрации stub-цели; реальная прошивка —
    # ESP-IDF-проект firmware/esp32c3.
    command -v riscv32-esp-elf-gcc >/dev/null 2>&1 || {
        echo "Phase 7: riscv32-esp-elf-gcc не найден — C3 stub на host-компиляторе." >&2; }
elif [[ "${TARGET}" != "mock" ]]; then
    command -v arm-none-eabi-gcc >/dev/null 2>&1 || {
        echo "Не найден arm-none-eabi-gcc" >&2
        echo "Ubuntu/Debian: sudo apt-get install -y gcc-arm-none-eabi binutils-arm-none-eabi libnewlib-arm-none-eabi libstdc++-arm-none-eabi-newlib" >&2
        exit 1; }

    # Для LTO нужен gcc-ar. AUTO включает LTO у stm32/stm32g4 и в Debug,
    # поэтому проверяем фактический режим, а не только тип сборки.
    case "${TARGET}" in
        stm32|stm32f4|stm32g4)
            if lto_enabled_for_arm; then
                command -v arm-none-eabi-gcc-ar >/dev/null 2>&1 || {
                    echo "Не найден arm-none-eabi-gcc-ar — он нужен для LTO." >&2
                    echo "Установите binutils-arm-none-eabi или добавьте -DMCFRAME_LTO=OFF." >&2
                    exit 1; }
            fi
            ;;
    esac
fi

# Первый запуск: коротко объясняем, что нужно и что появится.
if [[ ! -f "${BUILD_DIR}/CMakeCache.txt" ]]; then
    echo "Первый запуск: ${TARGET} / ${BUILD_TYPE}, каталог ${BUILD_DIR}"
    echo "  cmake: $(cmake --version | head -n1)"
    case "${TARGET}" in
        mock)
            echo "  Нужны: cmake >= 3.20 и компилятор C++ (g++ или clang++);"
            echo "         ASan/UBSan по умолчанию выключены: -DMCFRAME_SANITIZE=ON."
            echo "  Соберутся: ${BUILD_DIR}/example/example_host,"
            echo "             ${BUILD_DIR}/bootloader/bootloader_host и тесты."
            echo "  Дальше: ${BUILD_DIR}/example/example_host"
            echo "          ctest --test-dir ${BUILD_DIR} --output-on-failure"
            ;;
        stm32)
            echo "  Нужны: arm-none-eabi-gcc; для LTO — arm-none-eabi-gcc-ar;"
            echo "         для прошивки — st-flash (STM32CubeProgrammer/OpenOCD тоже подходят)."
            if [[ "${IMAGE_REQUESTED}" == "slot" ]]; then
                echo "  Соберутся (образ со слотами, OTA): ${BUILD_DIR}/example_fw.bin/.hex (слот A)"
                echo "             и ${BUILD_DIR}/bootloader_fw.bin/.hex (с 0x08000000)."
            else
                echo "  Соберутся: ${BUILD_DIR}/example_fw.bin/.hex (flat, 0x08000000)"
                echo "             и ${BUILD_DIR}/bootloader_fw.bin/.hex (с 0x08000000)."
                echo "  Образ со слотами и OTA: ./build.sh stm32 Release -DMCFRAME_IMAGE=slot"
            fi
            ;;
        stm32f4|stm32g4)
            echo "  STM32F4/G4 — Phase 3; нужны: arm-none-eabi-gcc;"
            echo "  для LTO — arm-none-eabi-gcc-ar; для прошивки — st-flash/OpenOCD."
            echo "  Соберутся self-test ${BUILD_DIR}/firmware/phase2/phase2_fw.elf,"
            echo "             ${BUILD_DIR}/firmware/phase3/phase3_fw.elf и загрузчик."
            ;;
        esp32c3)
            echo "  Phase 7 stub: достаточно cmake и компилятора C++;"
            echo "          реальная прошивка — ESP-IDF (firmware/esp32c3)."
            echo "  Проверка матрицы: python3 tools/target_plan.py --target esp32c3"
            ;;
    esac
    echo
fi

STUB_ARGS=()
case "${TARGET}" in
    esp32c3) STUB_ARGS+=("-DMCFRAME_PHASE0_STUB:BOOL=ON") ;;
esac

cmake -S . -B "${BUILD_DIR}" \
      -DCMAKE_TOOLCHAIN_FILE="${TOOLCHAIN}" \
      -DCMAKE_BUILD_TYPE="${BUILD_TYPE}" \
      -DMCU_TARGET="${TARGET}" \
      ${STUB_ARGS[@]+"${STUB_ARGS[@]}"} \
      ${EXTRA_CMAKE_ARGS[@]+"${EXTRA_CMAKE_ARGS[@]}"}

cmake --build "${BUILD_DIR}" --parallel

echo
echo "Сборка завершена: ${BUILD_DIR}"
if [[ "${TARGET}" == "mock" ]]; then
    echo "Артефакты:"
    echo "  пример:      ${BUILD_DIR}/example/example_host"
    echo "  загрузчик:   ${BUILD_DIR}/bootloader/bootloader_host"
    echo "Дальше:"
    echo "  ${BUILD_DIR}/example/example_host"
    echo "  ctest --test-dir ${BUILD_DIR} --output-on-failure"
elif [[ "${TARGET}" == "stm32" ]]; then
    # Режим образа берём из кэша CMake: аргумент мог быть передан через
    # -DMCFRAME_IMAGE=..., а подсказка должна совпадать с тем, что собрано.
    IMAGE_MODE="$(sed -n 's/^MCFRAME_IMAGE:[A-Z]*=//p' "${BUILD_DIR}/CMakeCache.txt" | head -n1)"
    SLOT_A_OFFSET="$(sed -n 's/^MCFRAME_FLASH_SLOT0_OFFSET:[A-Z]*=//p' "${BUILD_DIR}/CMakeCache.txt" | head -n1)"
    if [[ "${SLOT_A_OFFSET}" =~ ^[0-9]+$ ]]; then
        printf -v SLOT_A_ADDR '0x%08X' "${SLOT_A_OFFSET}"
    else
        SLOT_A_ADDR="0x08005000"
    fi
    if [[ "${IMAGE_MODE}" == "slot" ]]; then
        echo "Артефакты (образ со слотами, OTA):"
        echo "  загрузчик:   ${BUILD_DIR}/bootloader_fw.bin/.hex — 0x08000000"
        echo "  приложение:  ${BUILD_DIR}/example_fw.bin/.hex    — слот A, ${SLOT_A_ADDR}"
        echo
        echo "Первая прошивка (программатором):"
        echo "  st-flash write ${BUILD_DIR}/bootloader_fw.bin 0x08000000"
        echo "  st-flash write ${BUILD_DIR}/example_fw.bin    ${SLOT_A_ADDR}"
        echo "Дальше образ можно заливать по OTA (в приложении или в загрузчике,"
        echo "если он собран с -DMCFRAME_BOOTLOADER_OTA=ON)."
    else
        echo "Артефакты (flat-образ):"
        echo "  прошивка:    ${BUILD_DIR}/example_fw.bin/.hex — линкуется на 0x08000000"
        echo "  загрузчик:   ${BUILD_DIR}/bootloader_fw.bin/.hex собирается отдельно;"
        echo "               flat-образом он не используется и OTA в нём нет."
        echo
        echo "Первая прошивка (программатором):"
        echo "  st-flash write ${BUILD_DIR}/example_fw.bin 0x08000000"
        echo "Дальше: ./build.sh stm32 Release -DMCFRAME_IMAGE=slot — приложение в слоте A,"
        echo "        загрузчик с 0x08000000 и обновление по OTA."
    fi
elif [[ "${TARGET}" == "stm32f4" || "${TARGET}" == "stm32g4" ]]; then
    echo "Артефакты:"
    echo "  Phase 2 self-test: ${BUILD_DIR}/firmware/phase2/phase2_fw.elf"
    echo "  Phase 3 self-test: ${BUILD_DIR}/firmware/phase3/phase3_fw.elf"
    echo "  загрузчик:         ${BUILD_DIR}/bootloader_fw.bin/.hex"
    echo "Ядро/SysTick/FPU и периферия; цель — Phase 3."
else
    echo "Phase 7 stub: ${TARGET} зарегистрирован."
    echo "Прошивка/драйверы — ESP-IDF-проект firmware/esp32c3 (Phase 7)."
    echo "Проверка матрицы: python3 tools/target_plan.py --target ${TARGET}"
fi
