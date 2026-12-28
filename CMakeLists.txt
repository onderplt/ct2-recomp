cmake_minimum_required(VERSION 3.16)
project(ct2_recomp C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(CT2_USE_STATIC_RECOMP "Link statically recompiled generated/recomp_prg.c" OFF)

set(CT2_CORE_SOURCES
    src/core/ines.c
    src/core/patcher.c
    src/core/video_enhance.c
    src/core/ct2_mod.c
    src/core/ct2_hud.c
    src/core/ct2_replay.c
    src/core/nes_runtime.c
)

add_library(ct2_core STATIC ${CT2_CORE_SOURCES})
target_include_directories(ct2_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/core)

if(CT2_USE_STATIC_RECOMP)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/generated/recomp_prg.c")
        message(FATAL_ERROR "generated/recomp_prg.c not found. Run: python tools/recomp6502.py --rom <your.nes> --out generated")
    endif()
    target_sources(ct2_core PRIVATE generated/recomp_prg.c)
    target_include_directories(ct2_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/generated)
    target_compile_definitions(ct2_core PUBLIC CT2_USE_STATIC_RECOMP=1)
endif()

if(WIN32)
    add_executable(ct2_recomp src/platform/pc/main_win32.c)
    target_link_libraries(ct2_recomp PRIVATE ct2_core gdi32 winmm comdlg32 user32 xinput)
    if(MSVC)
        target_compile_options(ct2_core PRIVATE /W3 /O2)
        target_compile_options(ct2_recomp PRIVATE /W3 /O2)
    else()
        target_compile_options(ct2_core PRIVATE -Wall -Wextra -O2)
        target_compile_options(ct2_recomp PRIVATE -Wall -Wextra -O2)
    endif()
endif()

# Unit test runner (patcher + iNES + runtime smoke test)
add_executable(ct2_selftest tests/selftest.c)
target_link_libraries(ct2_selftest PRIVATE ct2_core)
