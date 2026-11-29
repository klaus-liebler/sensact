# CAN-Bootloader der CAN-Bus-Stationen: 0x0800'0000..0x0800'3FFF. Wird einmal per SWD geschrieben;
# danach kommt jede Firmware ueber den CAN-Bus (boot/boot_protocol.hpp, tools/sensact_f103_flash.py).
#
#   cmake --preset bootloader && cmake --build --preset bootloader         -> build/bootloader/sensact_f103_boot.bin
#   cmake --preset bootloader-f407 && cmake --build --preset bootloader-f407
#                                                                          -> build/bootloader-f407/sensact_f407_boot.bin
#
# Eigenes CMake-Projekt (eigener Build-Baum): der Linker-Skript des Chips kommt in rtoos mit der
# Chip-Bibliothek, und Bootloader und Firmware brauchen verschiedene.
cmake_minimum_required(VERSION 3.28)

set(SENSACT_BOARD "sensactup02" CACHE STRING "Board: sensactup02 | sensacths08 - setzt das Preset")
get_filename_component(_repos "${CMAKE_SOURCE_DIR}/../../../../.." ABSOLUTE)
set(RTOOS_DIR "${_repos}/rtoos" CACHE PATH "Checkout von klaus-liebler/rtoos")
if(NOT EXISTS "${RTOOS_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "${RTOOS_DIR}/CMakeLists.txt fehlt: rtoos neben sensact auschecken")
endif()
if(SENSACT_BOARD STREQUAL "sensactup02")
    set(_chip stm32f103)
    set(_target sensact_f103_boot)
elseif(SENSACT_BOARD STREQUAL "sensacths08")
    set(_chip stm32f407)
    set(_target sensact_f407_boot)
else()
    message(FATAL_ERROR "SENSACT_BOARD '${SENSACT_BOARD}' unbekannt (sensactup02 | sensacths08)")
endif()
if(NOT RTOS_CHIP STREQUAL _chip)
    message(FATAL_ERROR "Board ${SENSACT_BOARD} hat den ${_chip}, das Preset setzt RTOS_CHIP=${RTOS_CHIP}")
endif()

project(sensact_bootloader LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

get_filename_component(FIRMWARE_DIR "${CMAKE_SOURCE_DIR}/.." ABSOLUTE)
include(${FIRMWARE_DIR}/cmake/linker_script.cmake)
sensact_linker_script("${CMAKE_BINARY_DIR}/${_target}.ld" BOOTLOADER ${_chip})
string(TOUPPER "${_chip}" _chip_upper)
set(RTOS_${_chip_upper}_LINKER_SCRIPT "${CMAKE_BINARY_DIR}/${_target}.ld")

set(RTOS_SSH OFF)
add_subdirectory(${RTOOS_DIR} rtoos EXCLUDE_FROM_ALL)

rtos_add_firmware(${_target}
    SOURCES main.cpp
    LIBRARIES rtos_${_chip})
target_include_directories(${_target} PRIVATE ${CMAKE_SOURCE_DIR} ${FIRMWARE_DIR}/boot ${FIRMWARE_DIR}/src)
target_compile_definitions(${_target} PRIVATE SENSACT_CHIP_${_chip_upper})
target_compile_options(${_target} PRIVATE -Wall -Wextra)
