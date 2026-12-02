# Loaded before SDK/toolchain discovery. Use an isolated build directory.
set(PICO_BOARD zeptocore_rp2354b CACHE STRING "RP2354B Zeptocore carrier" FORCE)
set(PICO_BOARD_HEADER_DIRS "${CMAKE_CURRENT_LIST_DIR}/boards")
set(CORE_COMPILE_DEFINITIONS
    "${CMAKE_CURRENT_LIST_DIR}/../lib/cmake/zeptocore_screen_compile_definitions.cmake"
    CACHE FILEPATH "Screen firmware configuration" FORCE)
