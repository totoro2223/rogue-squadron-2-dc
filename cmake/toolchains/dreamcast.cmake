# Dreamcast (SH4, KallistiOS) toolchain file.
#
# Mirrors the pattern used in car2 (Carmageddon 2 DC port).
# KOS ships its own toolchain file, but it points CMake at kos-cc wrappers
# that a native Windows CMake cannot execute. This one calls sh-elf-gcc
# directly with the same flags.
#
# Usage (DreamSDK / MinGW shell):
#   export KOS_BASE=/opt/toolchains/dc/kos
#   export KOS_CC_BASE=/opt/toolchains/dc/sh-elf
#   cmake -S . -B build-dc \
#     -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/dreamcast.cmake \
#     -DR2_HOST_RECOMP=/path/to/r2recomp.exe
#
if(NOT DEFINED ENV{KOS_BASE} OR NOT DEFINED ENV{KOS_CC_BASE})
    message(FATAL_ERROR "Set KOS_BASE and KOS_CC_BASE (KallistiOS paths)")
endif()
file(TO_CMAKE_PATH "$ENV{KOS_BASE}" KOS_BASE)
file(TO_CMAKE_PATH "$ENV{KOS_CC_BASE}" KOS_CC_BASE)

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR sh4)
set(DREAMCAST TRUE)

find_program(CMAKE_C_COMPILER sh-elf-gcc PATHS "${KOS_CC_BASE}/bin" NO_DEFAULT_PATH REQUIRED)
find_program(CMAKE_CXX_COMPILER sh-elf-g++ PATHS "${KOS_CC_BASE}/bin" NO_DEFAULT_PATH REQUIRED)
set(CMAKE_ASM_COMPILER "${CMAKE_C_COMPILER}")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)

# -m4-single: the ABI libkallisti is built with (KOS 2.2 default). With
# -m4-single-only, float arguments reach the library in the wrong registers.
set(dc_flags "-m4-single -ml -mfsrra -mfsca -ffunction-sections -fdata-sections -matomic-model=soft-gusa -ftls-model=local-exec -fno-PIC -fno-PIE -D__DREAMCAST__ -D_arch_dreamcast=1 -isystem ${KOS_BASE}/include -isystem ${KOS_BASE}/kernel/arch/dreamcast/include -isystem ${KOS_BASE}/addons/include -isystem ${KOS_BASE}/../kos-ports/include")
set(CMAKE_C_FLAGS_INIT "${dc_flags}")
set(CMAKE_CXX_FLAGS_INIT "${dc_flags} -fno-exceptions -fno-rtti")
set(CMAKE_ASM_FLAGS_INIT "${dc_flags}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-nostdlib -T${KOS_BASE}/utils/ldscripts/shlelf.xc -L${KOS_BASE}/lib/dreamcast -L${KOS_BASE}/addons/lib/dreamcast -L${KOS_BASE}/../kos-ports/lib -Wl,--gc-sections")
set(CMAKE_C_STANDARD_LIBRARIES "-Wl,--start-group -lkallisti -lm -lc -lgcc -Wl,--end-group")
set(CMAKE_CXX_STANDARD_LIBRARIES "-Wl,--start-group -lstdc++ -lkallisti -lm -lc -lgcc -Wl,--end-group")
