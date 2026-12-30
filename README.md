# MCFrame

MCFrame — встраиваемый C++17-фреймворк для микроконтроллеров: собственное ядро с задачами и статической памятью, HAL, NVS, OTA с загрузчиком, сеть (W5500, RNDIS, MQTT, HTTP, TLS), USB, littlefs и shell. Целевые платформы — STM32F1/F4/G4 и ESP32-C3; хост-цель `mock` используется для тестов, fuzz и coverage.

Код рассчитан на C++17 без исключений и RTTI; в ядре нет `std::string`, `std::function` и динамического выделения — буферы и пулы статические. Справочник по API и контрактам — [docs/API.md](docs/API.md).

## Возможности

- **Ядро**: статические задачи и стеки, приоритетное вытеснение, sleep/block, mutex с priority inheritance и потолком приоритета, семафоры, очереди сообщений, mailbox, event flags, work queue.
- **Время**: системный тик, таймеры и периодические callback'и, календарные будильники, RTC wall clock, отложенные callback'и через work queue (выполняются в задаче, а не в ISR).
- **Память**: статический heap и пул стеков (LIFO), учёт, мониторинг и `heap_check()`.
- **NVS v3**: банки с шифрованием AES-CTR + HMAC-SHA256, чтение и миграция legacy-банков v2.
- **OTA**: два слота, загрузчик, политика целостности CRC32/SHA-256/подпись (ECDSA-P256), резервная копия метаданных, anti-rollback по `fw_version`.
- **Питание**: Sleep/STOP с RTC wakeup, замер нагрузки CPU, сторожевой таймер IWDG с участниками и stall-окнами.
- **Сеть**: W5500 (SPI), RNDIS, MQTT 3.1.1, HTTP/1.1, SNTP, DNS, TLS через mbedTLS (STM32) и штатный TLS-стек C3.
- **USB**: CDC ACM, DFU, MSC, RNDIS, composite-устройства.
- **ФС**: SD по SPI + littlefs без `malloc`.
- **Shell**: редактор строки с историей и tab-дополнением, `--yes` для опасных команд, restricted-режим, TCP shell с токеном, bind и фильтром peer.
- **Rust FFI**: `no_std`-приложение со статическим C ABI на F1/F4/G4 и host-smoke.
- **Диагностика**: fault-запись и shell-команды `ps`, `free`, `stats`, `log`, `power`, `net`, `ota`, `wd`.

## Поддерживаемые цели

| Цель (`MCU_TARGET`) | Плата/SoC | Что собирает |
|---|---|---|
| `mock` | хост | host-тесты, sanitizers, fuzz, coverage, 32-bit сборка |
| `stm32` | STM32F103 (F1) | загрузчик и прошивка flat/slot |
| `stm32f4` | STM32F407 (F4) | Phase 3 self-test (phase2/phase3), загрузчик; USB/ФС |
| `stm32g4` | STM32G431 (G4) | Phase 3 self-test (phase2/phase3), загрузчик |
| `esp32c3` | ESP32-C3 | Phase 7: stub-цель для матрицы на host; реальная прошивка — ESP-IDF |

TLS для F4/G4 включается автоматически при наличии сабмодуля mbedTLS и Python-зависимостей; `MCFRAME_MBEDTLS=ON/OFF` задаёт принудительно. Для G4 полный mbedTLS в слот 48 КБ не помещается.

## Требования

- Linux, CMake ≥ 3.20, Ninja или Make, git, gcc/g++ или clang.
- Подмодуль: `git submodule update --init --recursive` (mbedTLS; littlefs уже в репозитории).
- Для TLS на F4/G4 — Python-зависимости из `requirements-mbedtls.txt` (удобно в venv).
- ESP32-C3 — ESP-IDF 6.0.2 (в CI: образ `espressif/idf:v6.0.2`).
- Rust — `nightly-2026-07-22` и `rust-src` (зафиксировано в `rust-toolchain.toml`).
- Arm-тулчейн для STM32, задаваемый `cmake/toolchain-stm32*.cmake`.

## Быстрый старт

```bash
# Host-тесты
./build.sh mock Debug
ctest --test-dir .build/mock --output-on-failure     # 38 наборов; число растёт

# Host-тесты с ASan/UBSan (по умолчанию санитайзеры выключены)
./build.sh mock Debug -DMCFRAME_SANITIZE=ON
ctest --test-dir .build/mock --output-on-failure

# STM32F1
./build.sh stm32 Release                          # flat
./build.sh stm32 Release -DMCFRAME_IMAGE=slot     # загрузчик + два слота

# STM32F4/G4; TLS включается, если найдены mbedTLS и venv
python3 -m venv .build/mbedtls-venv
.build/mbedtls-venv/bin/pip install -r requirements-mbedtls.txt
export PATH="$PWD/.build/mbedtls-venv/bin:$PATH"
./build.sh stm32f4 Release
./build.sh stm32g4 Release

# ESP32-C3: stub-цель матрицы (это не прошивка)
./build.sh esp32c3 Release
# Реальная прошивка через ESP-IDF
./firmware/esp32c3/build.sh        # обёртка над idf.py, работает из пути с пробелами
# или: cd firmware/esp32c3 && idf.py set-target esp32c3 && idf.py build

# Rust
./build.sh stm32 Release -DMCFRAME_RUST_APP=ON -DMCFRAME_IMAGE=flat
./build.sh mock Release -DMCFRAME_RUST_APP=ON

# 32-bit host (нужен multilib)
sudo apt-get install -y g++-multilib lib32asan8 lib32ubsan1
./build.sh mock Debug -DMCFRAME_32BIT=ON -DMCFRAME_SANITIZE=ON
ctest --test-dir .build/mock --output-on-failure

# Fuzz (Clang/libFuzzer)
cmake -S . -B .build/fuzz -DMCU_TARGET=mock -DCMAKE_BUILD_TYPE=Debug \
  -DMCFRAME_FUZZ=ON -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
cmake --build .build/fuzz -j2
for t in .build/fuzz/tests/fuzz/fuzz_*; do "$t" -runs=2000; done

# Coverage (gcovr, порог 60%)
./tools/coverage.sh .build/coverage
```

`build.sh` не запускает тесты. Артефакты лежат в `.build/<target>/`. Для разных наборов опций используйте разные каталоги сборки.

## Карта проекта

| Каталог | Содержимое | API |
|---|---|---|
| `src/os/core/` | ядро: задачи, планировщик, примитивы, IPC, память, work queue | [ядро](docs/API.md#kernel), [синхронизация](docs/API.md#sync), [память](docs/API.md#memory) |
| `src/os/time/` | таймеры, отложенные callback'и, дата/время, RTC | [время](docs/API.md#time) |
| `src/os/` | NVS, OTA, загрузчик, питание, watchdog, лог, сети, USB, ФС, shell | [API](docs/API.md) |
| `src/hal/` | интерфейсы HAL (`IGpio`, `ISpi`, `IUart`, `INvs`, `INetwork`, `IBle`, …) | [HAL](docs/API.md#hal) |
| `src/boards/` | фасады плат `board::*` | [платы](docs/API.md#c3) |
| `src/platforms/` | платформенные адаптеры STM32, ESP32-C3 и mock | [HAL](docs/API.md#hal) |
| `src/app/` | пример приложения и штатные команды shell | [shell](docs/API.md#shell) |
| `tests/` | host-тесты, fuzz-цели, тестовые HAL | [тесты](docs/API.md#tests) |
| `firmware/esp32c3/` | ESP-IDF-проект C3 | [C3](docs/API.md#c3) |
| `rust/` | Rust-приложение и FFI | [Rust](docs/API.md#rust) |
| `tools/` | coverage, матрица целей, `mcflash` | [сборка](docs/API.md#build) |

## Статус и известные ограничения

- F1 flat: внутренняя NVS 2 КБ, метаданные OTA 2 КБ; на F1 slot внутренней NVS нет.
- F1 slot: загрузчик 20 КБ, слоты 52 КБ, метаданные 2 КБ + резерв 2 КБ; резерв включён, отчёт об аварии и отладочные логи по умолчанию выключены. Библиотека и загрузчик для F1 slot собираются с `-Oz`, поэтому всё помещается. В режиме signed загрузчик F1 проверяет маркер `kRecFlagSignOk` и hash, подпись проверяет OTA-приёмник приложения.
- F4 slot: загрузчик 32 КБ (проверяет подпись ECDSA), слот A 320 КБ, слот B 384 КБ, метаданные 16 КБ + резерв 16 КБ, NVS 32 КБ сразу за загрузчиком. Политика `signed` требует `-DMCFRAME_OTA_PUBLIC_KEY`; по умолчанию проверяется CRC32.
- G4: загрузчик 20 КБ (с `MCFRAME_LTO=AUTO` в Debug тоже включается LTO, иначе образ не помещается), слоты 48 КБ, метаданные 4 КБ + резерв 4 КБ, внутренняя NVS 4 КБ; mbedTLS целиком в слот не помещается.
- F4/G4: PLL и делители после STOP восстанавливаются, RTC wakeup настроен, фактическое время сна учитывается, VTOR сохраняется при смене профиля; HIL на железе не прогонялся.
- C3: Wi-Fi CLI `wifi`, `wifi <ssid>`, `wifi scan`; пароль не принимается в командной строке и вводится с маскированием. Без `CONFIG_NVS_ENCRYPTION` пароль в NVS не сохраняется (только RAM); с включённым шифрованием — сохраняется. TLS только 1.2, IPv6 выключен. BLE-провижининг по умолчанию требует Mitm-pairing со случайным passkey и открывается только на время окна `ble prov [1..600]`; произвольный GATT-сервер не поддерживается.
- RNDIS-фабрика — минимальный TCP на 1–2 сокета (без SACK и очереди ретрансмиссий); для полного стека есть `rndis_lwip`.
- W5500, USB на G4, RNDIS, BLE GATT, SD/littlefs и радио C3 требуют проверки на железе (HIL); результаты HIL пока не зафиксированы.
- NVS-значение по умолчанию ограничено 512 байтами; CA-бандл может не поместиться в один ключ.
- littlefs не потокобезопасен; FAT не поддерживается.
- Rust FFI проверяет поколения хэндлов (повторно использовать закрытый слот нельзя), обёртки не копируются и не передаются между потоками; `no_std`, без аллокатора и libc.

## Недавние изменения

- NVS v3: шифрованные банки и чтение/миграция старых зашифрованных банков v2.
- OTA: политика подписи загрузки (ECDSA-P256, `MCFRAME_BOOT_SECURITY=signed`), anti-rollback по `fw_version`, резервная копия метаданных.
- Shell: редактор строки до 128 байт (UTF-8, история, tab с аргументами, Ctrl+C), `--yes` для опасных команд (`reboot`, `ota activate/rollback`), restricted-режим, TCP shell с токеном, обязательным bind и фильтром peer, обработка CR/LF; `free` показывает largest/frag, `ps` выровнен.
- ESP32-C3: интерактивный Wi-Fi (`wifi`, `wifi <ssid>`, `wifi scan`), маскированный ввод пароля, сохранение пароля только при включённом NVS-шифровании; BLE-провижининг с Mitm-паролем и временным окном.
- Сеть: единый контракт Socket (таймауты, частичная запись, закрытие), W5500 listen/accept/peer, DHCP renew, RNDIS корректно обрабатывает FIN после данных, TLS считает connect и handshake по общему дедлайну, HTTP читает ответ до EOF.
- Питание: RTC wakeup на F4/G4 и восстановление PLL/делителей после STOP; F1 STOP в критической секции; прескалер RTC по LSE/LSI.
- Время: отложенные callback'и таймеров через work queue со счётчиком потерь, атомарное чтение тика.
- Сборка/CI: 32-bit host, матрица опций, `BUILD_TESTING=OFF`, установка SDK, signed boot F1/G4, fuzz-smoke, coverage с порогом 60%.

## CI

Воркфлоу в `.github/workflows/` проверяет:

- host-тесты `mock` Debug (с ASan/UBSan) и Release;
- 32-bit сборку (`MCFRAME_32BIT=ON`), отдельную задачу sanitizers и `mock`-сборку без санитайзеров по умолчанию;
- матрицу опций: `MCFRAME_MAX_CORES` (включая проверку фактического числа ядер), `MCFRAME_META_BACKUP`, `MCFRAME_BOOT_SECURITY=signed`, глобальный аллокатор, лимиты задач/приоритетов/NVS;
- `python3 tools/target_plan.py --check` и проверку `firmware/esp32c3/sdkconfig.defaults` на дубликаты/итоговые значения;
- конфигурацию с `BUILD_TESTING=OFF` (тестовые цели не создаются) и установку SDK с внешним потребителем `find_package(MCFrame CONFIG)`;
- кросс-сборку F1 (flat/shell/slot) и F4/G4 (phase2/phase3), а также signed boot для F1 и G4;
- сборку прошивки C3 через ESP-IDF 6.0.2, проверки проекта и тесты `mcflash`;
- Rust (host-линковка и ARM staticlib);
- mbedTLS-тесты;
- fuzz-smoke (2000 итераций на цель) и coverage (порог 60%).

## HIL-чеклист

- [ ] W5500: линк, DHCP, DNS, TCP/HTTP, переподключение после потери кабеля, IRQ.
- [ ] F4/G4 USB: дескрипторы, CDC (echo/shell), DFU (DNLOAD/MANIFEST/UPLOAD), MSC (READ/WRITE/CSW, hotplug), composite CDC+DFU; G4 PMA/BCDR.
- [ ] C3 TLS: CA, HTTPS GET/MQTT, отклонение неверного CA/host, переподключение после потери Wi-Fi.
- [ ] RNDIS: DHCP, ARP/ICMP, control-запросы, TCP через `RndisFactory` (включая FIN после данных), HTTP.
- [ ] BLE: подключение, discovery, read/write, CCCD/notify; пейринг и GATT-сервер.
- [ ] SD/littlefs: `Card::init`, mount/format, чтение/запись/erase, поведение при потере питания, общий SPI с W5500.
- [ ] C3: `wifi` (маскированный пароль), `wifi scan`, сохранение пароля при NVS-шифровании, HTTPS-OTA.

## Лицензия

Лицензия — в файле [LICENSE](LICENSE).
