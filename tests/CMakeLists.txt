# tests/CMakeLists.txt
# Тесты ядра запускаются только на mock-платформе: они используют
# платформенные заглушки (таймеры, критические секции) и не требуют железа.
if(NOT MCU_TARGET STREQUAL "mock")
    return()
endif()

# libFuzzer-цели — отдельная явно запрошенная опция MCFRAME_FUZZ, не тесты
# ctest. Всё остальное в этом файле — тесты: при -DBUILD_TESTING=OFF
# не создаётся ни одна тестовая цель (и внешний потребитель не получает
# лишние mc_tests_* цели).
if(MCFRAME_FUZZ)
    add_subdirectory(fuzz)
endif()

if(NOT BUILD_TESTING)
    return()
endif()

add_executable(mc_tests test_os.cpp)
target_link_libraries(mc_tests PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# Глобальный аллокатор: заголовок блока и realloc обязаны брать одно смещение
# (kHeapHeader). Тест вызывает ядро аллокатора напрямую: подменить malloc
# в ASan-сборке нельзя — ASan вызывает его до main().
add_executable(mc_tests_memory test_memory.cpp)
target_link_libraries(mc_tests_memory PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_memory PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

add_executable(mc_tests_async test_async.cpp)
target_link_libraries(mc_tests_async PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_async PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# P0: запись об аварии, очередь ожидания, PI, таймаут, сторожевой маркер.
add_executable(mc_tests_fault test_fault.cpp)
target_link_libraries(mc_tests_fault PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_fault PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# SMP: межъядерный контракт (IPI) и удаление задачи на другом ядре.
add_executable(mc_tests_smp test_smp.cpp)
target_link_libraries(mc_tests_smp PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_smp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# P1: IPC, WorkQueue, log, shell, статистика и round-robin.
add_executable(mc_tests_ipc test_ipc.cpp)
target_link_libraries(mc_tests_ipc PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_ipc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# Phase 1: HAL-интерфейсы, mock-реализации, SpiDevice, board facade, kernel API.
add_executable(mc_tests_hal test_hal.cpp)
target_link_libraries(mc_tests_hal PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_hal PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# Phase 2: host-модели регистров F4/G4 (пока без драйверов).
add_executable(mc_tests_f4regs host/test_stm32f4_regs.cpp)
target_link_libraries(mc_tests_f4regs PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_f4regs PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/host)

# Phase 3: F1 GPIO/SPI/PWM на модели регистров.
add_executable(mc_tests_stm32periph
    host/test_stm32_periph.cpp
    host/stm32_regs_fake.cpp
    host/fake_dma.cpp)
target_link_libraries(mc_tests_stm32periph PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_stm32periph PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/host
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/stm32)
target_compile_definitions(mc_tests_stm32periph PRIVATE
    MCFRAME_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_definitions(mc_tests_stm32periph PRIVATE
    MCFRAME_STM32_REGS_FAKE=1
    STM32F10X_MD=1)

add_executable(mc_tests_periph test_uart_i2c.cpp)
target_link_libraries(mc_tests_periph PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_periph PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/${MCU_TARGET})

# Криптография: стандартные тестовые векторы (FIPS/NIST/RFC) и проверки на
# каждый исправленный дефект модуля.
add_executable(mc_tests_crypto test_crypto.cpp)
target_link_libraries(mc_tests_crypto PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_crypto PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# ─────────── HAL-логика STM32-драйверов: три стратегии на ПК ───────────
#
# Собираются НАСТОЯЩИЕ заголовки platforms/stm32 (uart_stm32.hpp,
# i2c_stm32.hpp), но вместо MMIO подставляется программная модель регистров
# (tests/host/stm32_regs_fake.*). Переключатель подмены — MCFRAME_STM32_REGS_FAKE,
# его читает ровно один файл: platforms/stm32/stm32_regs.hpp.
#
# Платформа сборки при этом остаётся mock: тесту нужны платформенные
# заглушки ядра (таймер, критические секции). Контракт platform_dma_*
# реализован моделью DMA1 в tests/host/fake_dma.cpp — в mock-сборке его
# больше никто не предоставляет.
add_executable(mc_tests_stm32hal
    host/test_stm32_hal.cpp
    host/stm32_regs_fake.cpp
    host/fake_dma.cpp)
target_link_libraries(mc_tests_stm32hal PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_stm32hal PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/host
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/stm32)
target_compile_definitions(mc_tests_stm32hal PRIVATE
    MCFRAME_STM32_REGS_FAKE=1
    STM32F10X_MD=1)


# ─────────── F1: USART2/USART3 тем же async-автоматом, что USART1 ───────────
add_executable(mc_tests_uart_multi
    host/test_uart_multi.cpp
    host/stm32_regs_fake.cpp
    host/fake_dma.cpp)
target_link_libraries(mc_tests_uart_multi PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_uart_multi PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/host
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/stm32)
target_compile_definitions(mc_tests_uart_multi PRIVATE
    MCFRAME_STM32_REGS_FAKE=1
    STM32F10X_MD=1)

# ─────────── Арбитр каналов DMA: очередь работ (без железа) ───────────
#
# Работы здесь — заглушки, поэтому проверяется именно арбитрация: ожидание
# занятого канала, параллельность разных каналов, FIFO, пара каналов разом,
# переполнение очереди, отмена и таймаут. Контракт platform_dma_* берётся у
# той же модели DMA1, что и в тестах HAL-логики.
add_executable(mc_tests_dma_arbiter
    host/test_dma_arbiter.cpp
    host/stm32_regs_fake.cpp
    host/fake_dma.cpp)
target_link_libraries(mc_tests_dma_arbiter PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_dma_arbiter PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/host
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/stm32)

# ─────────── Супервизор энергосбережения: сон и статистика нагрузки ───────────
#
# Политика сна проверяется на модели энергосбережения mock-платформы
# (src/platforms/mock/platform_power_mock.hpp): источник пробуждения можно
# «снять», будильник — сделать грубым, платформу — заставить отказать во
# входе. Именно эти состояния на железе приводят к «уснул и не проснулся».
add_executable(mc_tests_power test_power.cpp)
target_link_libraries(mc_tests_power PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_power PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/${MCU_TARGET})

# ─────────── Энергосбережение STM32: STOP, RTC, EXTI, профиль частоты ───────────
#
# Собирается НАСТОЯЩИЙ power_stm32.cpp (тот же файл, что уходит в прошивку) с
# флагом MCFRAME_STM32_DEEP_SLEEP=1 и моделью регистров RTC/PWR/EXTI/FLASH/SCB/
# SysTick. Проверяется последовательность ухода в STOP: вооружённый будильник
# до остановки ядра, остановленный SysTick, снятые флаги, измеренное время сна,
# возвращённое тактирование.
add_executable(mc_tests_stm32power
    host/test_stm32_power.cpp
    host/stm32_regs_fake.cpp
    ../src/platforms/stm32/power_stm32.cpp)
target_link_libraries(mc_tests_stm32power PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_stm32power PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/host
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/stm32)
target_compile_definitions(mc_tests_stm32power PRIVATE
    MCFRAME_STM32_REGS_FAKE=1
    MCFRAME_STM32_DEEP_SLEEP=1)

# ─────────── Энергосбережение F4/G4: STOP + RTC wakeup ───────────
#
# Настоящие power_m4.cpp и rtc_m4.cpp на модели регистров. Проверяется
# настройка источника RTC wakeup (WUCKSEL), маршрут через EXTI line 22 и
# NVIC, а также снятие всего этого после STOP.
add_executable(mc_tests_stm32m4_power
    host/test_stm32m4_power.cpp
    ../src/platforms/stm32f4g4/rtc_m4.cpp
    ../src/platforms/stm32f4g4/power_m4.cpp)
target_link_libraries(mc_tests_stm32m4_power PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_stm32m4_power PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/host
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/stm32f4g4)
target_compile_definitions(mc_tests_stm32m4_power PRIVATE
    MCFRAME_STM32M4_REGS_FAKE=1)

# G4: RTCv3/TAMP, PWR CR1/CR2 и RCC PLLCFGR по раскладке G4.
add_executable(mc_tests_stm32m4_power_g4
    host/test_stm32m4_power_g4.cpp
    ../src/platforms/stm32f4g4/rtc_m4.cpp
    ../src/platforms/stm32f4g4/power_m4.cpp)
target_link_libraries(mc_tests_stm32m4_power_g4 PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_stm32m4_power_g4 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/host
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/stm32f4g4)
target_compile_definitions(mc_tests_stm32m4_power_g4 PRIVATE
    MCFRAME_STM32M4_REGS_FAKE=1
    MCFRAME_SOC_STM32G4=1)

# Проверка реальных (не fake) смещений регистров stm32m4_min.h.
add_executable(mc_tests_stm32m4_regs host/test_stm32m4_regs.cpp)
target_link_libraries(mc_tests_stm32m4_regs PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_stm32m4_regs PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/stm32f4g4)
add_executable(mc_tests_stm32m4_g4_regs host/test_stm32m4_regs.cpp)
target_link_libraries(mc_tests_stm32m4_g4_regs PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_stm32m4_g4_regs PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/stm32f4g4)
target_compile_definitions(mc_tests_stm32m4_g4_regs PRIVATE
    MCFRAME_SOC_STM32G4=1)

# ─────────── Сторожевой таймер: слежение за участниками и посмертная запись ───────────
#
# Политика сторожа проверяется на модели (src/platforms/mock/platform_watchdog_mock.hpp):
# модель НЕ перезагружает хост, а считает, сколько раз железо сработало бы, —
# поэтому проверяется именно решение сервиса (кто опоздал, когда прекратилось
# кормление, что записано в регистры, переживающие сброс) и согласование с
# глубоким сном (сон не должен быть длиннее срока сторожа).
add_executable(mc_tests_watchdog test_watchdog.cpp)
target_link_libraries(mc_tests_watchdog PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_watchdog PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/${MCU_TARGET})

# ─────────── Сторожевой таймер STM32: IWDG, BKP, причина сброса ───────────
#
# Собирается настоящий watchdog_stm32.cpp на модели регистров. Модель
# воспроизводит две вещи, на которых чаще всего ошибаются: запись PR/RLR без
# ключа 0x5555 теряется, а флаги PVU/RVU снимаются не мгновенно (значит, их
# надо ДОЖДАТЬСЯ). Проверяется и расчёт таймаута по разбросу LSI 30–60 кГц:
# обещанный срок обязан быть гарантированным минимумом.
add_executable(mc_tests_stm32watchdog
    host/test_stm32_watchdog.cpp
    host/stm32_regs_fake.cpp
    ../src/platforms/stm32/watchdog_stm32.cpp)
target_link_libraries(mc_tests_stm32watchdog PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_stm32watchdog PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/host
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/stm32)
target_compile_definitions(mc_tests_stm32watchdog PRIVATE MCFRAME_STM32_REGS_FAKE=1)


# ─────────── Декларативная карта пинов: конфликты на этапе компиляции ───────────
add_executable(mc_tests_board_pins test_board_pins.cpp)
target_link_libraries(mc_tests_board_pins PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_board_pins PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)


# ─────────── Типобезопасное время: Duration/TimePoint и округление ───────────
add_executable(mc_tests_time_units test_time_units.cpp)
target_link_libraries(mc_tests_time_units PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_time_units PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)


# ─────────── F4: маршруты DMA и карта пинов (без железа) ───────────
add_executable(mc_tests_m4_drivers test_m4_drivers.cpp)
target_link_libraries(mc_tests_m4_drivers PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_m4_drivers PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/stm32f4g4)


# ─────────── OTA meta journal: append вместо стирания сектора ───────────
add_executable(mc_tests_ota_meta test_ota_meta.cpp)
target_link_libraries(mc_tests_ota_meta PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_ota_meta PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# ─────────── Rust C ABI: линковка staticlib с C++ (опционально) ───────────
if(MCFRAME_RUST_APP AND TARGET mcframe_rust_app)
    add_executable(mc_tests_rust test_rust_bridge.cpp)
    add_dependencies(mc_tests_rust mcframe_rust_app)
    target_link_libraries(mc_tests_rust PRIVATE MCFrame::MCFrame ${MCFRAME_RUST_STATICLIB})
    target_include_directories(mc_tests_rust PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
endif()

# ─────────── STM32F1 RTC backend на модели регистров ───────────
add_executable(mc_tests_stm32rtc
    host/test_rtc_stm32.cpp
    host/stm32_regs_fake.cpp
    ../src/platforms/stm32/rtc_stm32.cpp)
target_link_libraries(mc_tests_stm32rtc PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_stm32rtc PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/host
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/stm32)
target_compile_definitions(mc_tests_stm32rtc PRIVATE
    MCFRAME_STM32_REGS_FAKE=1
    STM32F10X_MD=1)

# ─────────── W5500: SPI Ethernet + net::Factory на модели регистров ───────────
add_executable(mc_tests_w5500 test_w5500.cpp)
target_link_libraries(mc_tests_w5500 PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_w5500 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# ─────────── USB device: CDC-ACM, DFU, MSC на mock-HAL ───────────
add_executable(mc_tests_usb test_usb.cpp)
target_link_libraries(mc_tests_usb PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_usb PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# ─────────── Сеть: сокеты, MQTT, HTTP, SNTP ───────────
add_executable(mc_tests_net test_net.cpp)
target_link_libraries(mc_tests_net PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_net PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# ─────────── RTC wall clock: перенос времени через сброс ───────────
add_executable(mc_tests_rtc test_rtc.cpp)
target_link_libraries(mc_tests_rtc PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_rtc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# ─────────── Phase 6: NVS, две копии банка, CRC, power-fail ───────────
add_executable(mc_tests_nvs test_nvs.cpp)
target_link_libraries(mc_tests_nvs PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_nvs PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# ─────────── OTA: приём прошивки, проверка, продолжение, активация ───────────
#
# Собирается настоящий os/ota (тот же код, что уходит в прошивку) поверх
# mock-платформы: носитель — модель встроенной Flash (128 КБ, страница 1 КБ,
# запись только «в стёртое»), интерфейсы — транспорт в памяти и mock-UART.
# Тест содержит и ВТОРУЮ сторону протокола (хост-отправителя), поэтому
# проверяется спецификация целиком, а не только приёмник.
add_executable(mc_tests_ota test_ota.cpp)
target_link_libraries(mc_tests_ota PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_ota PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/${MCU_TARGET})

# ─────────── Загрузчик: выбор слота, проверка образа, переход ───────────
#
# Собирается настоящий os/boot поверх mock-платформы: носитель — модель
# встроенной Flash, «прыжок» — модель (boot_mock.hpp), которая запоминает адрес,
# VTOR и запрет прерываний. Так решения загрузчика проверяются без платы, а
# «прыжок в мусор» проверяется на РЕАЛЬНЫХ байтах вектора в модели носителя.
add_executable(mc_tests_boot test_boot.cpp)
target_link_libraries(mc_tests_boot PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_boot PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/platforms/${MCU_TARGET})

    add_test(NAME core_selftest COMMAND mc_tests)
    set_tests_properties(core_selftest PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME memory_allocator COMMAND mc_tests_memory)
    set_tests_properties(memory_allocator PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME async_io COMMAND mc_tests_async)
    set_tests_properties(async_io PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME uart_i2c COMMAND mc_tests_periph)
    set_tests_properties(uart_i2c PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME stm32_hal_strategies COMMAND mc_tests_stm32hal)
    set_tests_properties(stm32_hal_strategies PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME dma_arbiter COMMAND mc_tests_dma_arbiter)
    set_tests_properties(dma_arbiter PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME power_supervisor COMMAND mc_tests_power)
    set_tests_properties(power_supervisor PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME stm32_power COMMAND mc_tests_stm32power)
    set_tests_properties(stm32_power PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME stm32m4_power COMMAND mc_tests_stm32m4_power)
    set_tests_properties(stm32m4_power PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME stm32m4_power_g4 COMMAND mc_tests_stm32m4_power_g4)
    set_tests_properties(stm32m4_power_g4 PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME stm32m4_regs COMMAND mc_tests_stm32m4_regs)
    set_tests_properties(stm32m4_regs PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME stm32m4_g4_regs COMMAND mc_tests_stm32m4_g4_regs)
    set_tests_properties(stm32m4_g4_regs PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME watchdog COMMAND mc_tests_watchdog)
    set_tests_properties(watchdog PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME stm32_watchdog COMMAND mc_tests_stm32watchdog)
    set_tests_properties(stm32_watchdog PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME boot COMMAND mc_tests_boot)
    set_tests_properties(boot PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME nvs COMMAND mc_tests_nvs)
    set_tests_properties(nvs PROPERTIES FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME ota COMMAND mc_tests_ota)
    set_tests_properties(ota PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    # Криптография считается дольше прочих: ECC — программная арифметика
    # по модулю, поэтому таймаут задан явно (mock-сборка идёт с ASan/UBSan).
    add_test(NAME crypto COMMAND mc_tests_crypto)
    set_tests_properties(crypto PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL"
        TIMEOUT 300)

    add_test(NAME fault_and_wait COMMAND mc_tests_fault)
    set_tests_properties(fault_and_wait PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME smp_ipi COMMAND mc_tests_smp)
    set_tests_properties(smp_ipi PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME ipc_shell COMMAND mc_tests_ipc)
    set_tests_properties(ipc_shell PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME hal_interfaces COMMAND mc_tests_hal)
    set_tests_properties(hal_interfaces PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME f4_regs COMMAND mc_tests_f4regs)
    set_tests_properties(f4_regs PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME stm32_periph COMMAND mc_tests_stm32periph)

    add_test(NAME board_pins COMMAND mc_tests_board_pins)

    add_test(NAME time_units COMMAND mc_tests_time_units)

    add_test(NAME ota_meta COMMAND mc_tests_ota_meta)
    add_test(NAME rtc COMMAND mc_tests_rtc)
    add_test(NAME net COMMAND mc_tests_net)
    add_test(NAME usb COMMAND mc_tests_usb)
    add_test(NAME stm32rtc COMMAND mc_tests_stm32rtc)
    add_test(NAME w5500 COMMAND mc_tests_w5500)
    if(TARGET mc_tests_rust)
        add_test(NAME rust COMMAND mc_tests_rust)
    endif()

    add_test(NAME uart_multi COMMAND mc_tests_uart_multi)
    set_tests_properties(uart_multi PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

    add_test(NAME m4_drivers COMMAND mc_tests_m4_drivers)
    set_tests_properties(m4_drivers PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")
    set_tests_properties(time_units PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")
    set_tests_properties(board_pins PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")
    set_tests_properties(stm32_periph PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")

add_executable(mc_tests_rndis test_rndis_factory.cpp)
target_link_libraries(mc_tests_rndis PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_rndis PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME rndis COMMAND mc_tests_rndis)

add_executable(mc_tests_littlefs test_littlefs.cpp)
target_link_libraries(mc_tests_littlefs PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_littlefs PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME littlefs COMMAND mc_tests_littlefs)

add_executable(mc_tests_core_count test_core_count.cpp)
target_link_libraries(mc_tests_core_count PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_core_count PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME core_count COMMAND mc_tests_core_count)
set_tests_properties(core_count PROPERTIES FAIL_REGULAR_EXPRESSION "FAIL")

# Опции сборки: проверяем, что значение из CMake-опции реально дошло до
# скомпилированного кода. Ожидание передаётся отдельным макросом, а не
# берётся из того же MCFRAME_* define, иначе дубль -D в toolchain-файле
# (как раньше с MCFRAME_MAX_CORES=2 в mock) остался бы незамеченным.
add_executable(mc_tests_build_config test_build_config.cpp)
target_link_libraries(mc_tests_build_config PRIVATE MCFrame::MCFrame)
target_include_directories(mc_tests_build_config PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_definitions(mc_tests_build_config PRIVATE
    MCFRAME_EXPECTED_MAX_CORES=${MCFRAME_MAX_CORES}
    MCFRAME_EXPECTED_MAX_PRIORITIES=${MCFRAME_MAX_PRIORITIES}
    MCFRAME_EXPECTED_MAX_TASKS=${MCFRAME_MAX_TASKS}
    MCFRAME_EXPECTED_NVS_VALUE_MAX=${MCFRAME_NVS_VALUE_MAX}
    MCFRAME_EXPECTED_NVS_MAX_KEYS=${MCFRAME_NVS_MAX_KEYS})
add_test(NAME build_config COMMAND mc_tests_build_config)
set_tests_properties(build_config PROPERTIES FAIL_REGULAR_EXPRESSION "FAIL")

if(MCFRAME_OVERRIDE_GLOBAL_ALLOCATOR)
    add_executable(mc_tests_global_allocator test_global_allocator.cpp)
    target_link_libraries(mc_tests_global_allocator PRIVATE MCFrame::MCFrame)
    target_include_directories(mc_tests_global_allocator PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/..)
    add_test(NAME global_allocator COMMAND mc_tests_global_allocator)
    set_tests_properties(global_allocator PROPERTIES
        FAIL_REGULAR_EXPRESSION "FAIL")
endif()

if(MCFRAME_MBEDTLS)
    add_executable(mc_tests_tls_mbedtls test_tls_mbedtls.cpp)
    target_link_libraries(mc_tests_tls_mbedtls PRIVATE MCFrame::Tls)
    target_include_directories(mc_tests_tls_mbedtls PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
    add_test(NAME tls_mbedtls COMMAND mc_tests_tls_mbedtls)
endif()
