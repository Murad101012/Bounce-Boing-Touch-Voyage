cmake_minimum_required(VERSION 3.22.1)
project(bounce_boing_voyage C)

get_filename_component(REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../../.." ABSOLUTE)
set(SDL3_DIR "${REPO_ROOT}/build/android-sdl3")
set(RECOMP_GAME_DIR "${REPO_ROOT}/build/recomp/game")
set(RECOMP_NR_DIR "${REPO_ROOT}/build/recomp/nrenderer")

add_subdirectory("${SDL3_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/SDL3" EXCLUDE_FROM_ALL)

set(RECOMP_CFLAGS -O2 -fomit-frame-pointer -w -ffunction-sections -fdata-sections -ffp-contract=off -fno-math-errno -fno-strict-aliasing)
set(HARNESS_CFLAGS -O3 -fomit-frame-pointer -w -ffunction-sections -fdata-sections -ffp-contract=off -fno-math-errno -fno-strict-aliasing)

file(GLOB GAME_CODE_SRCS "${RECOMP_GAME_DIR}/code*.c")
list(APPEND GAME_CODE_SRCS "${RECOMP_GAME_DIR}/entries.c")
add_library(recomp_game OBJECT ${GAME_CODE_SRCS})
target_include_directories(recomp_game PRIVATE "${RECOMP_GAME_DIR}")
target_compile_options(recomp_game PRIVATE ${RECOMP_CFLAGS})

file(GLOB NR_CODE_SRCS "${RECOMP_NR_DIR}/code*.c")
list(APPEND NR_CODE_SRCS "${RECOMP_NR_DIR}/entries-nr.c")
add_library(recomp_nr OBJECT ${NR_CODE_SRCS})
target_include_directories(recomp_nr PRIVATE "${RECOMP_NR_DIR}")
target_compile_options(recomp_nr PRIVATE ${RECOMP_CFLAGS})

add_library(main SHARED
    "${REPO_ROOT}/tools/armlift/harness.c"
    $<TARGET_OBJECTS:recomp_game>
    $<TARGET_OBJECTS:recomp_nr>
)

target_include_directories(main PRIVATE
    "${RECOMP_GAME_DIR}"
    "${REPO_ROOT}/tools/armlift"
)

target_compile_options(main PRIVATE ${HARNESS_CFLAGS})
target_link_options(main PRIVATE -Wl,--gc-sections -Wl,--strip-all)

target_link_libraries(main PRIVATE
    SDL3::SDL3
    GLESv2
    EGL
    android
    log
    m
)
