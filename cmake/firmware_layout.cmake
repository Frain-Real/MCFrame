# cmake/firmware_layout.cmake
# ---------------------------------------------------------------------------
# РАСКЛАДКА FLASH ДЛЯ СХЕМЫ «ЗАГРУЗЧИК + ДВА СЛОТА» — В ОДНОМ МЕСТЕ.
#
# ЗАЧЕМ ЭТОТ ФАЙЛ. Адреса слотов нужны ТРЕМ разным сборкам:
#   * загрузчику — чтобы стереть и записать нужный слот;
#   * приложению в слоте — чтобы знать, где оно лежит, и не затереть соседа;
#   * линкеру — чтобы разложить код по правильным адресам.
# Если числа задавать в трёх местах, однажды они разойдутся — и это будет не
# «странная ошибка», а стёртая прошивка. Поэтому числа живут ЗДЕСЬ, отсюда
# уходят и в линкер (--defsym), и в C++ (compile definitions), а заголовок
# os/boot/boot_layout.hpp собирает из них раскладку.
#
# Значения по умолчанию — для STM32F103RB (128 КБ Flash, страница 1 КБ):
#   загрузчик 0x08000000, 20 КБ │ слот A 0x08005000, 52 КБ
#   слот B    0x08012000, 52 КБ │ метаданные 0x0801F000, 2 КБ
#   резерв метаданных 0x0801F800, 2 КБ
# Итого 128 КБ из 128 — вся Flash. Запас есть ВНУТРИ областей (загрузчик
# занимает ≈19.05 КБ из 20, приложение ≈51 из 52): так правка в любой из них не
# требует перекраивать раскладку, а «влезет ли» видно сразу по сборке.
#
# ПОЧЕМУ ИМЕННО ТАКИЕ ЧИСЛА (измерено, а не «на глаз»):
#   * загрузчик без приёма OTA занимает ≈19.05 КБ — 20 КБ даёт запас, не
#     заставляя перекраивать раскладку;
#   * 52 КБ на слот — предел, при котором на плате со 128 КБ остаётся ДВА слота
#     (то есть откат), метаданные и запас: «минимальное» приложение примера
#     занимает ≈49 КБ;
#   * загрузчик С приёмом OTA (MCFRAME_BOOTLOADER_OTA=ON) занимает ~49 КБ: для
#     него нужен свой, больший размер загрузчика — и тогда на два слота места
#     уже не хватает. Это осознанный выбор, а не «недоделка».
# ---------------------------------------------------------------------------

if(MCU_TARGET STREQUAL "stm32f4")
    # F4: 32K boot (секторы 0-1: ECDSA-проверка подписи) +
    # 32K NVS (секторы 2-3) + 320K слот A (секторы 4-6) +
    # 384K слот B (секторы 7-9) + 16K meta (сектор 10) +
    # 16K meta-backup (сектор 11). Итого 800K из 1M; слот A — 0x10000.
    # Метаданные лежат в своём секторе 10; backup — в отдельном секторе 11.
    #
    # ВНИМАНИЕ: это НЕСОВМЕСТИМО с прежней F4-раскладкой (boot 16K, meta
    # 0x4000, слот A 448K, слот B 0x80000). Старое приложение под новым
    # загрузчиком писало бы метаданные в сектор 1 нового 32K-загрузчика, а
    # новое приложение под старым загрузчиком не нашло бы метаданные в
    # 0xC0000. Поэтому загрузчик и приложение ОБЯЗАНЫ прошиваться вместе;
    # каждая сборка несёт в образе метку MCFRAME_FLASH_LAYOUT_VERSION (см.
    # os/boot/boot_layout.hpp), и загрузчик/приложение отказываются работать
    # со смешанной парой. При несовместимом изменении раскладки увеличьте
    # MCFRAME_FLASH_LAYOUT_VERSION.
    set(_layout_boot "32K")
    set(_layout_slot "320K")
    set(_layout_slot1 "384K")
    set(_layout_total "1M")
    set(_layout_meta "16K")
    set(_layout_meta_backup "16K")
elseif(MCU_TARGET STREQUAL "stm32g4")
    set(_layout_meta "4K")
    # 20K boot + 2*48K slots + 4K meta + 4K meta-backup + 4K NVS = 128K.
    # Слот 48K вместо 52K освобождает место под NVS и backup.
    set(_layout_boot "20K")
    # G4: 20K boot + 2*48K slots + 4K meta + 4K meta-backup + 4K NVS = 128K.
    set(_layout_slot "48K")
    set(_layout_total "128K")
    set(_layout_meta_backup "4K")
else()
    set(_layout_boot "20K")
    set(_layout_total "128K")
    # F1 flat не имеет OTA-загрузчика, но может иметь NVS. Чтобы не
    # пересекаться, делим хвост: слоты 50K+50K, NVS 2K, meta 2K; backup
    # включается только явно (AUTO для F1 flat его выключает, и хвост 4K).
    # F1 slot: boot 20K, слоты 52K+52K, meta 2K и backup 2K (-Oz).
    if(MCU_TARGET STREQUAL "stm32" AND MCFRAME_IMAGE STREQUAL "flat")
        set(_layout_slot "50K")
        set(_layout_meta "2K")
        set(_layout_meta_backup "2K")
    else()
        set(_layout_slot "52K")
        set(_layout_meta "2K")
        set(_layout_meta_backup "2K")
    endif()
endif()

# Осознанно выключенный backup освобождает зарезервированную под него область.
if(NOT _mcframe_meta_backup)
    set(_layout_meta_backup "0K")
endif()

set(MCFRAME_FLASH_BOOT_SIZE "${_layout_boot}" CACHE STRING
    "Размер загрузчика (начало Flash): 0x08000000 + этот размер = слот A")
set(MCFRAME_FLASH_SLOT_SIZE "${_layout_slot}" CACHE STRING
    "Размер слота A приложения (кратен странице Flash)")
if(NOT DEFINED _layout_slot1)
    set(_layout_slot1 "${_layout_slot}")
endif()
set(MCFRAME_FLASH_SLOT1_SIZE "${_layout_slot1}" CACHE STRING
    "Размер слота B приложения")
set(MCFRAME_FLASH_META_BACKUP_SIZE "${_layout_meta_backup}" CACHE STRING
    "Резервная область meta (0 — backup выключен)")
set(MCFRAME_FLASH_META_SIZE "${_layout_meta}" CACHE STRING
    "Область метаданных OTA: журнал append-only (F4 — 16K, остальные — 4K)")
set(MCFRAME_FLASH_TOTAL "${_layout_total}" CACHE STRING
    "Размер Flash платы: раскладка обязана в него влезать (STM32F103RB — 128K,
     STM32F103RC — 256K)")

# Значения ниже вычисляются из трёх выше: слоты идут подряд, метаданные — после
# них. Так «слот B» не может случайно оказаться внутри слота A.
#
# ВАЖНО: math(EXPR) не понимает суффиксы «K»/«M» — «16K» он прочитает как 16.
# Поэтому суффиксы разбираются здесь, а не «на удачу».
function(mcframe_bytes out value)
    string(TOUPPER "${value}" _v)
    if(_v MATCHES "^([0-9]+)K$")
        math(EXPR ${out} "${CMAKE_MATCH_1} * 1024")
    elseif(_v MATCHES "^([0-9]+)M$")
        math(EXPR ${out} "${CMAKE_MATCH_1} * 1024 * 1024")
    elseif(_v MATCHES "^([0-9]+)$")
        math(EXPR ${out} "${CMAKE_MATCH_1}")
    else()
        message(FATAL_ERROR "MCFrame: не разобрать размер '${value}'")
    endif()
    set(${out} "${${out}}" PARENT_SCOPE)
endfunction()

mcframe_bytes(_boot_size "${MCFRAME_FLASH_BOOT_SIZE}")
mcframe_bytes(_slot_size "${MCFRAME_FLASH_SLOT_SIZE}")
mcframe_bytes(_slot1_size "${MCFRAME_FLASH_SLOT1_SIZE}")
mcframe_bytes(_meta_size "${MCFRAME_FLASH_META_SIZE}")
mcframe_bytes(_meta_backup_size "${MCFRAME_FLASH_META_BACKUP_SIZE}")
mcframe_bytes(_flash_total "${MCFRAME_FLASH_TOTAL}")
math(EXPR _flash_base  "0x08000000")

# ── NVS: отдельная область, не пересекающаяся со слотами/meta ───────────────
#
# F4: NVS лежит СРАЗУ ЗА загрузчиком (32K), в секторах 2-3 (по 16K). Это
# единственный безопасный вариант на 1 МБ: секторы F4 — 16/64/128K, а слоты
# и meta занимают остальное. 32K = два банка по 16K, каждый — целый сектор.
# Flat-образ F4 линкуется только до начала NVS (32K): self-test в неё не
# влезает и не должен.
# F1/G4: NVS — в конце Flash. G4 4K (flat/slot), F1 4K только flat;
# F1 slot 0 (128K заняты boot 20K + 2*52K + meta + backup).
if(MCU_TARGET STREQUAL "stm32f4")
    set(_default_nvs "32K")
elseif(MCU_TARGET STREQUAL "stm32g4")
    set(_layout_meta "4K")
    # 20K boot + 2*48K slots + 4K meta + 4K backup + 4K NVS = 128K.
    set(_default_nvs "4K")
elseif(MCU_TARGET STREQUAL "stm32" AND MCFRAME_IMAGE STREQUAL "flat")
    set(_default_nvs "2K")
else()
    set(_default_nvs "0")
endif()
set(MCFRAME_NVS_FLASH_SIZE "${_default_nvs}" CACHE STRING
    "Размер области NVS (0 — без внутренней NVS)")
# Версия несовместимости раскладки образов. Вшивается в загрузчик и
# приложение (kImageLayoutTag) и проверяется при загрузке/инициализации OTA.
# Увеличивайте при любом изменении, из-за которого старый boot/app не может
# работать с новым.
set(MCFRAME_FLASH_LAYOUT_VERSION "2" CACHE STRING
    "Версия метки раскладки образов (boot и app обязаны совпадать)")
mcframe_bytes(_nvs_size "${MCFRAME_NVS_FLASH_SIZE}")
if(MCU_TARGET STREQUAL "stm32" AND MCFRAME_IMAGE STREQUAL "slot"
   AND _nvs_size GREATER 0)
    message(FATAL_ERROR
        "MCFrame: внутренняя NVS ${_nvs_size} Б не помещается в slot-образ "
        "STM32F1: вся Flash занята bootloader + двумя слотами + metadata. "
        "Соберите flat-образ или задайте -DMCFRAME_NVS_FLASH_SIZE=0 и "
        "подключите внешнее хранилище через hal::INvs.")
endif()
if(_nvs_size GREATER _flash_total)
    message(FATAL_ERROR "MCFrame: NVS ${_nvs_size} Б больше Flash ${_flash_total} Б")
endif()

if(MCU_TARGET STREQUAL "stm32f4")
    # NVS — сразу за загрузчиком (секторы 2-3); слот A — с 0x10000;
    # метаданные — после слотов (сектор 10, 0xC0000), backup — сектор 11.
    math(EXPR _nvs_offset "${_boot_size}")
    math(EXPR _slot0_off  "${_nvs_offset} + ${_nvs_size}")
    math(EXPR _slot1_off  "${_slot0_off} + ${_slot_size}")
    math(EXPR _meta_off   "${_slot1_off} + ${_slot1_size}")
    math(EXPR _meta_backup_off "${_meta_off} + ${_meta_size}")
    math(EXPR _flash_end  "${_meta_backup_off} + ${_meta_backup_size}")
else()
    math(EXPR _slot0_off  "0 + ${_boot_size}")
    math(EXPR _slot1_off  "${_slot0_off} + ${_slot_size}")
    if(MCU_TARGET STREQUAL "stm32" AND MCFRAME_IMAGE STREQUAL "flat")
        # Хвост: [NVS 2K][meta 2K][backup при MCFRAME_META_BACKUP=ON].
        # При умолчаниях backup=0, поэтому NVS начинается с 124 КБ
        # (126976 Б) — это и есть предел flat-образа в линкере.
        math(EXPR _nvs_offset "${_flash_total} - ${_nvs_size} - ${_meta_size} - ${_meta_backup_size}")
        math(EXPR _meta_off   "${_nvs_offset} + ${_nvs_size}")
        math(EXPR _meta_backup_off "${_meta_off} + ${_meta_size}")
        math(EXPR _flash_end  "${_flash_total}")
    else()
        math(EXPR _nvs_offset "${_flash_total} - ${_nvs_size}")
        math(EXPR _meta_off   "${_slot1_off} + ${_slot1_size}")
        # Backup идёт сразу за meta: на G4 — до NVS, на F1/mock — в хвосте.
        math(EXPR _meta_backup_off "${_meta_off} + ${_meta_size}")
        if(MCU_TARGET STREQUAL "stm32g4")
            math(EXPR _flash_end "${_nvs_offset} + ${_nvs_size}")
        else()
            math(EXPR _flash_end "${_meta_backup_off} + ${_meta_backup_size}")
        endif()
    endif()
endif()

set(MCFRAME_FLASH_SLOT0_OFFSET ${_slot0_off} CACHE INTERNAL "Смещение слота A")
set(MCFRAME_FLASH_SLOT1_OFFSET ${_slot1_off} CACHE INTERNAL "Смещение слота B")
set(MCFRAME_FLASH_META_OFFSET  ${_meta_off}  CACHE INTERNAL "Смещение метаданных")
set(MCFRAME_FLASH_META_BACKUP_OFFSET ${_meta_backup_off} CACHE INTERNAL "Смещение backup meta")
set(MCFRAME_FLASH_END          ${_flash_end} CACHE INTERNAL "Занято под схему")
set(MCFRAME_NVS_OFFSET ${_nvs_offset} CACHE INTERNAL "Смещение NVS от начала Flash")
set(MCFRAME_NVS_SIZE   ${_nvs_size}   CACHE INTERNAL "Размер области NVS")
message(STATUS "MCFrame: NVS ${_nvs_size} Б по смещению ${_nvs_offset}")

# Явная проверка пересечения NVS с раскладкой OTA. Для F1 flat области
# разделены: NVS 124..126 КБ, meta 126..128 КБ.
if(_nvs_size GREATER 0)
    math(EXPR _nvs_end "${_nvs_offset} + ${_nvs_size}")
    math(EXPR _meta_end "${_meta_off} + ${_meta_size}")
    if(_nvs_offset LESS _flash_total AND _nvs_end GREATER _meta_off AND
       _meta_end GREATER _nvs_offset)
        message(FATAL_ERROR
            "MCFrame: NVS (${_nvs_offset}..${_nvs_end}) пересекается с OTA "
            "metadata (${_meta_off}..${_meta_end}). Уменьшите NVS/meta или "
            "используйте внешнее хранилище.")
    endif()
endif()

# Проверка, что схема влезает в Flash ПЛАТЫ: если нет — сборка обязана упасть
# здесь, а не «странно» работать на железе (например, слот окажется за
# пределами кристалла, и запись в него просто не сработает).
if(_flash_end GREATER _flash_total)
    message(FATAL_ERROR
        "MCFrame: раскладка Flash не влезает в ${MCFRAME_FLASH_TOTAL}: "
        "занято ${_flash_end} байт, доступно ${_flash_total}.\n"
        "Уменьшите MCFRAME_FLASH_SLOT_SIZE или MCFRAME_FLASH_BOOT_SIZE, "
        "либо укажите реальный размер платы в MCFRAME_FLASH_TOTAL.\n"
        "Если загрузчик собран с приёмом OTA (MCFRAME_BOOTLOADER_OTA=ON), он "
        "занимает ≈48 КБ — на 128 КБ Flash это оставляет слоты по ≈38 КБ; "
        "приём в загрузчике имеет смысл на плате с большим Flash.")
endif()

message(STATUS "MCFrame: раскладка Flash: загрузчик ${_boot_size} Б, "
               "слот A ${_slot_size} Б (${_slot0_off}), слот B ${_slot1_size} Б "
               "(${_slot1_off}), метаданные ${_meta_size} Б (${_meta_off}), "
               "meta-backup ${_meta_backup_size} Б (${_meta_backup_off}); "
               "занято ${_flash_end} из ${_flash_total}")

# ── Определения для C++: раскладка из одного источника ──
#
# boot_layout.hpp собирает из них Layout, поэтому загрузчик и приложение видят
# ОДНИ И ТЕ ЖЕ адреса, даже если схему поменяли в командной строке cmake.
function(mcframe_flash_layout target)
    target_compile_definitions(${target} PRIVATE
        MCFRAME_FLASH_BOOT_SIZE=${_boot_size}
        MCFRAME_FLASH_SLOT_SIZE=${_slot_size}
        MCFRAME_FLASH_SLOT0_OFFSET=${_slot0_off}
        MCFRAME_FLASH_SLOT1_OFFSET=${_slot1_off}
        MCFRAME_FLASH_SLOT1_SIZE=${_slot1_size}
        MCFRAME_FLASH_META_OFFSET=${_meta_off}
        MCFRAME_FLASH_META_SIZE=${_meta_size}
        MCFRAME_FLASH_META_BACKUP_OFFSET=${_meta_backup_off}
        MCFRAME_FLASH_META_BACKUP_SIZE=${_meta_backup_size}
        MCFRAME_FLASH_LAYOUT_VERSION=${MCFRAME_FLASH_LAYOUT_VERSION})
endfunction()

# ── Линкер-скрипт: у КАЖДОЙ прошивки он свой ──
#
# Раньше скрипт подключался глобально (через mcu_flags), и этого хватало ровно
# до появления ВТОРОЙ прошивки: загрузчик живёт с 0x08000000, приложение — по
# адресу слота, и один -T на обе сборки означал бы, что одна из них собрана по
# чужой карте памяти.
#
# Значения передаются через --defsym, а скрипты берут их через DEFINED(...):
# порядок опций важен — defsym обязан стоять ДО -T в одной и той же команде
# линковки (иначе DEFINED() вернёт false и адрес останется «по умолчанию»).
function(mcframe_firmware target script origin length)
    if(NOT EXISTS "${script}")
        message(FATAL_ERROR "mcframe_firmware(${target}): нет линкер-скрипта ${script}")
    endif()
    get_filename_component(_dir "${script}" DIRECTORY)
    # Карта линковки — СВОЯ на каждый образ и ОТНОСИТЕЛЬНАЯ: при двух прошивках
    # общий -Map оставлял бы карту только последней собранной, а абсолютный путь
    # к каталогу сборки может содержать пробелы (у нас содержит), и тогда линкер
    # получает обрезанный путь. Относительный путь разрешается от каталога
    # сборки этой цели.
    target_link_options(${target} PRIVATE
        -Wl,-Map=${target}.map
        -L${_dir}                                  # путь для INCLUDE внутри скрипта
        -Wl,--defsym=_flash_origin_override=${origin}
        -Wl,--defsym=_flash_length_override=${length}
        -T${script})
endfunction()

# Абсолютные адреса (то, что нужно линкеру).
math(EXPR MCFRAME_FLASH_SLOT0_ADDR "0x08000000 + ${_slot0_off}")
math(EXPR MCFRAME_FLASH_SLOT1_ADDR "0x08000000 + ${_slot1_off}")
math(EXPR MCFRAME_FLASH_BOOT_ADDR "0x08000000")

# Скрипты образов (общая часть — linker_sections.ld).
if(MCU_TARGET STREQUAL "stm32f4")
    set(MCFRAME_LINKER_DIR "${CMAKE_SOURCE_DIR}/src/platforms/stm32f4" CACHE INTERNAL "")
elseif(MCU_TARGET STREQUAL "stm32g4")
    set(_layout_meta "4K")
    set(MCFRAME_LINKER_DIR "${CMAKE_SOURCE_DIR}/src/platforms/stm32g4" CACHE INTERNAL "")
else()
    set(MCFRAME_LINKER_DIR "${CMAKE_SOURCE_DIR}/src/platforms/stm32" CACHE INTERNAL "")
endif()
set(MCFRAME_LINKER_FLAT "${MCFRAME_LINKER_DIR}/linker.ld"        CACHE INTERNAL "Обычная прошивка")
set(MCFRAME_LINKER_BOOT "${MCFRAME_LINKER_DIR}/linker_boot.ld"   CACHE INTERNAL "Загрузчик")
set(MCFRAME_LINKER_SLOT "${MCFRAME_LINKER_DIR}/linker_slot.ld"   CACHE INTERNAL "Приложение в слоте")

# Обёртки: «обычная прошивка», «загрузчик», «приложение в слоте N».
function(mcframe_firmware_flat target)
    # Flat-образ не должен налезать на NVS в конце Flash.
    set(_flat_len ${_flash_total})
    if(_nvs_size GREATER 0)
        if(MCU_TARGET STREQUAL "stm32f4")
            # Flat-образ F4 живёт только до meta-журнала (16K): дальше
            # начинаются meta, NVS и слоты. Self-test F4 — phase3_slot.
            set(_flat_len ${_meta_off})
        elseif(MCU_TARGET STREQUAL "stm32" AND MCFRAME_IMAGE STREQUAL "flat")
            # F1 flat: до NVS/meta, которые занимают последние 4 КБ.
            set(_flat_len ${_nvs_offset})
        elseif(MCU_TARGET STREQUAL "stm32g4" AND MCFRAME_IMAGE STREQUAL "flat")
            # G4 flat: до meta/backup/NVS; self-test не должен их затирать.
            set(_flat_len ${_meta_off})
        else()
            math(EXPR _flat_len "${_flash_total} - ${_nvs_size}")
        endif()
    endif()
    mcframe_firmware(${target} "${MCFRAME_LINKER_FLAT}" ${_flash_base} ${_flat_len})
endfunction()

function(mcframe_firmware_bootloader target)
    mcframe_firmware(${target} "${MCFRAME_LINKER_BOOT}"
                     ${MCFRAME_FLASH_BOOT_ADDR} ${_boot_size})
endfunction()

function(mcframe_firmware_slot target slot_index)
    if(slot_index EQUAL 0)
        mcframe_firmware(${target} "${MCFRAME_LINKER_SLOT}"
                         ${MCFRAME_FLASH_SLOT0_ADDR} ${_slot_size})
    else()
        mcframe_firmware(${target} "${MCFRAME_LINKER_SLOT}"
                         ${MCFRAME_FLASH_SLOT1_ADDR} ${_slot1_size})
    endif()
endfunction()
