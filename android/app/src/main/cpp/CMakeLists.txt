cmake_minimum_required(VERSION 3.22.1)
project(ct2recomp_android C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(CT2_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../..")

add_library(ct2recomp SHARED
    jni_bridge.c
    ${CT2_ROOT}/src/core/ines.c
    ${CT2_ROOT}/src/core/patcher.c
    ${CT2_ROOT}/src/core/video_enhance.c
    ${CT2_ROOT}/src/core/ct2_mod.c
    ${CT2_ROOT}/src/core/ct2_hud.c
    ${CT2_ROOT}/src/core/ct2_replay.c
    ${CT2_ROOT}/src/core/nes_runtime.c
)

target_include_directories(ct2recomp PRIVATE
    ${CT2_ROOT}/src/core
)

find_library(log-lib log)
find_library(android-lib android)

target_link_libraries(ct2recomp
    ${log-lib}
    ${android-lib}
)
