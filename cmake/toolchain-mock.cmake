# cmake/toolchain-mock.cmake — сборка и отладка на ПК.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(MCU_ARCH_FLAGS "")

set(MCU_C_FLAGS   -Wall -Wextra -Wshadow -Wconversion -Werror=return-type)
set(MCU_CXX_FLAGS -Wall -Wextra -Wshadow -Wconversion -Werror=return-type)
# MCFRAME_MAX_CORES задаётся только опцией root CMakeLists.txt и приходит
# в цель через target_compile_definitions. Раньше здесь был второй
# -DMCFRAME_MAX_CORES=2, который перекрывал опцию и делал её no-op.
set(MCU_DEFINES   -DMCFRAME_TEST_HOOKS=1)

if(MCFRAME_32BIT)
    set(CMAKE_SYSTEM_PROCESSOR i386)
    list(APPEND MCU_ARCH_FLAGS -m32)
endif()

# ASan/UBSan здесь не включаем: флаги и сама опция MCFRAME_SANITIZE
# (default OFF) задаются в корневом CMakeLists.txt — один источник истины.
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    list(APPEND MCU_C_FLAGS   -g -O0)
    list(APPEND MCU_CXX_FLAGS -g -O0)
else()
    list(APPEND MCU_C_FLAGS   -g -O2)
    list(APPEND MCU_CXX_FLAGS -g -O2)
endif()
