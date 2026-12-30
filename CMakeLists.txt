cmake_minimum_required(VERSION 3.13)
include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)
project(flippydrive C CXX ASM)
pico_sdk_init()

if(NOT CMAKE_C_COMPILER_ID STREQUAL "GNU" OR NOT CMAKE_C_COMPILER_VERSION VERSION_EQUAL "14.2.0")
    message(WARNING "The 1.4.6 comparison uses Arm GCC 14.2.0. See docs/BUILD.md.")
endif()
if(NOT PICO_SDK_VERSION_STRING VERSION_EQUAL "2.1.1")
    message(WARNING "The 1.4.6 comparison uses Pico SDK 2.1.1. See docs/BUILD.md.")
endif()

set(FD_VERSION 0.4.1)

# SDK settings that differ from PICO_BOARD=pico, read from the images: flash_range_erase/
# program assert against a 16 MB flash, and stdio_put_string takes no stdout mutex.
add_compile_definitions(PICO_FLASH_SIZE_BYTES=0x1000000 PICO_STDOUT_MUTEX=0)

# Linked after hardware_i2c in both images: its object follows i2c.c's in the original.
add_library(fd_sysclk INTERFACE)
target_sources(fd_sysclk INTERFACE ${CMAKE_CURRENT_LIST_DIR}/common/sysclk.c)
target_link_libraries(fd_sysclk INTERFACE hardware_clocks)

add_subdirectory(third_party/fatfs)
add_subdirectory(third_party/esp-serial-flasher)
add_subdirectory(bootloader)
add_subdirectory(main-ode)
