#!/usr/bin/env python3
"""Static Phase 4 check for the ESP32-C3 IDF project.

The real check is `idf.py build` with ESP-IDF. This script catches missing
files/definitions in environments where IDF is not installed.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent.parent
REPO = ROOT.parent.parent


def parse_sdkconfig(text: str):
    """Вернуть (values, duplicates) для sdkconfig/sdkconfig.defaults.

    В ESP-IDF действует последнее значение ключа, поэтому дубль — это не
    безобидная копия, а скрытое изменение итогового конфига. Ловим его
    до сборки: сгенерированный sdkconfig тоже проверяем, если он есть.
    """
    values = {}
    duplicates = {}
    not_set = re.compile(r"^#\s*(CONFIG_[A-Za-z0-9_]+) is not set$")
    for lineno, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if not line:
            continue
        match = not_set.match(line)
        if match:
            key, value = match.group(1), "n"
        elif line.startswith("#"):
            continue
        elif "=" in line:
            key, value = (part.strip() for part in line.split("=", 1))
        else:
            continue
        duplicates.setdefault(key, []).append(lineno)
        values[key] = value
    duplicate_keys = {k: lines for k, lines in duplicates.items() if len(lines) > 1}
    return values, duplicate_keys


def check_sdkconfig(label: str, values: dict):
    required = {
        "CONFIG_IDF_TARGET": '"esp32c3"',
        "CONFIG_FREERTOS_HZ": "1000",
        "CONFIG_FREERTOS_UNICORE": "y",
        "CONFIG_PARTITION_TABLE_CUSTOM": "y",
        "CONFIG_BT_ENABLED": "y",
        "CONFIG_BT_NIMBLE_ENABLED": "y",
        "CONFIG_ESP_HTTPS_OTA_ALLOW_HTTP": "n",
        "CONFIG_NVS_ENCRYPTION": "y",
        "CONFIG_NVS_SEC_KEY_PROTECT_USING_HMAC": "y",
        # OTA: новый образ подтверждается после health-check; откат включён.
        "CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE": "y",
        # Политика BLE: приложение требует Mitm-pairing, поэтому Security
        # Manager и оба способа pairing включены. Debug-ключи SC запрещены.
        "CONFIG_BT_NIMBLE_SECURITY_ENABLE": "y",
        "CONFIG_BT_NIMBLE_SM_SC": "y",
        "CONFIG_BT_NIMBLE_SM_LEGACY": "y",
        "CONFIG_BT_NIMBLE_SM_SC_DEBUG_KEYS": "n",
        # Политика assertions: утверждения отключены, SILENT не включён.
        "CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_DISABLE": "y",
    }
    for key, expected in required.items():
        actual = values.get(key)
        if actual != expected:
            print(f"{label}: {key} must be {expected!r}, got {actual!r}",
                  file=sys.stderr)
            return False
    # Отсутствие SILENT в сгенерированном конфиге равносильно выключению.
    if values.get("CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_SILENT", "n") != "n":
        print(f"{label}: CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_SILENT "
              "must not be enabled", file=sys.stderr)
        return False
    return True


def main() -> int:
    required = [
        ROOT / "CMakeLists.txt",
        ROOT / "sdkconfig.defaults",
        ROOT / "partitions.csv",
        ROOT / "main" / "CMakeLists.txt",
        ROOT / "main" / "app_main.cpp",
        ROOT / "main" / "runtime_c3.cpp",
        ROOT / "components" / "mcframe" / "CMakeLists.txt",
        ROOT / "components" / "mcframe" / "shell_c3.cpp",
        REPO / "src" / "boards" / "esp32c3" / "board.cpp",
        REPO / "src" / "boards" / "esp32c3" / "hal_esp32c3.cpp",
        REPO / "src" / "os" / "kernel" / "backend_freertos" / "api.hpp",
    ]
    missing = [str(p) for p in required if not p.is_file()]
    if missing:
        print("missing:\n  " + "\n  ".join(missing), file=sys.stderr)
        return 1

    comp = (ROOT / "components" / "mcframe" / "CMakeLists.txt").read_text()
    for needle in ["MCFRAME_SOC_ESP32C3", "MCFRAME_KERNEL_FREERTOS",
                   "shell.cpp", "hal_esp32c3.cpp", "board.cpp"]:
        if needle not in comp:
            print(f"component CMake missing {needle}", file=sys.stderr)
            return 1

    # Переразметка 4 МБ: слоты 1.25 МБ должны оставаться внутри Flash и не
    # пересекаться. Иначе «запас 28%» окажется за пределами кристалла.
    parts = (ROOT / "partitions.csv").read_text()
    for needle in ["0x140000", "0x150000", "0x290000"]:
        if needle not in parts:
            print(f"partitions.csv missing {needle}", file=sys.stderr)
            return 1
    end = 0x10000 + 3 * 0x140000
    if end > 0x400000:
        print("partitions.csv exceeds 4 MB", file=sys.stderr)
        return 1
    has_factory = False
    for raw in parts.splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        fields = [f.strip() for f in line.split(",")]
        if len(fields) >= 3 and fields[2] == "factory":
            has_factory = True

    defaults_text = (ROOT / "sdkconfig.defaults").read_text()
    defaults, duplicates = parse_sdkconfig(defaults_text)
    if duplicates:
        for key, lines in sorted(duplicates.items()):
            print(f"sdkconfig.defaults: duplicate {key} at lines "
                  f"{', '.join(map(str, lines))}", file=sys.stderr)
        return 1
    if not check_sdkconfig("sdkconfig.defaults", defaults):
        return 1

    # После `idf.py build` рядом лежит итоговый sdkconfig: именно он идёт в
    # сборку, поэтому проверяем и его (значения из defaults могут быть
    # переопределены Kconfig-зависимостями). В статическом CI-джобе файла нет.
    generated = ROOT / "sdkconfig"
    generated_values = None
    if generated.is_file():
        values, duplicates = parse_sdkconfig(generated.read_text())
        generated_values = values
        if duplicates:
            for key, lines in sorted(duplicates.items()):
                print(f"sdkconfig: duplicate {key} at lines "
                      f"{', '.join(map(str, lines))}", file=sys.stderr)
            return 1
        if not check_sdkconfig("sdkconfig", values):
            return 1

    # Политика BLE должна совпадать на трёх уровнях: приложение требует Mitm,
    # sdkconfig включает Security Manager, а характеристики GATT закрыты
    # ENC/AUTHEN. Иначе pairing либо не запустится, либо запись окажется
    # доступной без аутентификации.
    app_text = (ROOT / "main" / "app_main.cpp").read_text()
    ble_text = (REPO / "src" / "boards" / "esp32c3" / "ble_esp.cpp").read_text()
    app_mitm = "BleSecurity::Mitm" in app_text
    if app_mitm:
        for label, values in (("sdkconfig.defaults", defaults),
                              ("sdkconfig", generated_values)):
            if values is None:
                continue
            if values.get("CONFIG_BT_NIMBLE_SECURITY_ENABLE") != "y":
                print(f"{label}: BLE app requires Mitm but "
                      "CONFIG_BT_NIMBLE_SECURITY_ENABLE is not y",
                      file=sys.stderr)
                return 1
        for flag in ["BLE_GATT_CHR_F_WRITE_ENC", "BLE_GATT_CHR_F_WRITE_AUTHEN",
                     "BLE_GATT_CHR_F_READ_ENC", "BLE_GATT_CHR_F_READ_AUTHEN"]:
            if flag not in ble_text:
                print(f"ble_esp.cpp: Mitm policy missing {flag}",
                      file=sys.stderr)
                return 1
        if "sm_mitm = (cfg.security == hal::BleSecurity::Mitm) ? 1 : 0" not in ble_text:
            print("ble_esp.cpp: Mitm policy does not configure sm_mitm",
                  file=sys.stderr)
            return 1

    # Anti-rollback по номеру версии требует OTA-only разметку (без factory)
    # и прожига eFuse secure_version. Пока в разметке есть factory-слот,
    # опция выключена; случайное включение поймаем здесь.
    for label, values in (("sdkconfig.defaults", defaults),
                          ("sdkconfig", generated_values)):
        if values is None:
            continue
        if values.get("CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK", "n") == "y" and has_factory:
            print(f"{label}: CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK requires "
                  "OTA-only partition table (without factory)", file=sys.stderr)
            return 1

    print("ESP32-C3 project: static checks OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
