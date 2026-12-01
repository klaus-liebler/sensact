# Sensact-CAN-Bus-Stationen mit rto5s:
#   sensactUp Rev 0.2 (STM32F103CBT6): SNSCT_L1_LVNG_UP, SNSCT_L1_KTCH_UP, SNSCT_L3_WORK_HS
#   sensactHS08 (STM32F407VET6):        SNSCT_L3_TECH_HS_1
#
#   dotnet run --project ../builder -- GenerateCanStationFiles --model Sattlerstrasse16 --nodeId SNSCT_L1_LVNG_UP
#   cmake --preset lvng && cmake --build --preset lvng        -> build/lvng/sensact_f103.elf/.bin
#   cmake --preset l3tech && cmake --build --preset l3tech    -> build/l3tech/sensact_f407.elf/.bin
#
# Die Apps sind die der ESP32-Basis (espidf-components/sensact-applicationmodel); die Station
# bekommt ihre Konfiguration (BestBinaryBuffers, vom Builder aus dem XML-Hausmodell) einkompiliert.
# Das Ergebnis ist ein Paket aus Firmware und Hausmodell: es liegt ab 0x0800'4000 hinter dem
# CAN-Bootloader (bootloader/, boot/boot_protocol.hpp) und kommt mit tools/sensact_f103_flash.py ueber den
# CAN-Bus auf die Station (oder per SWD an 0x0800'4000).
# Das Board (SENSACT_BOARD, vom Preset) bestimmt den Chip (RTOS_CHIP) und muss zum Board der Station
# im Hausmodell passen (generated/<Station>/board.txt vom Builder).
# Nachbar-Repositories (wie bei den Host-Tests der Apps): rto5s und espidf-components neben sensact.
cmake_minimum_required(VERSION 3.28)

set(SENSACT_NODE "" CACHE STRING "Station (Hausmodell), z. B. SNSCT_L1_LVNG_UP - setzt das Preset")
set(SENSACT_BOARD "" CACHE STRING "Board der Station: sensactup02 | sensacths08 - setzt das Preset")
get_filename_component(_repos "${CMAKE_SOURCE_DIR}/../../.." ABSOLUTE)
set(RTO5S_DIR "${_repos}/rto5s" CACHE PATH "Checkout von klaus-liebler/rto5s")
set(ESPIDF_COMPONENTS_DIR "${_repos}/espidf-components" CACHE PATH "Checkout von klaus-liebler/espidf-components")
set(SENSACT_GENERATED_DIR "${CMAKE_SOURCE_DIR}/../generated" CACHE PATH
    "Vom Builder erzeugte modellunabhaengige Dateien (common/*.inc, wsprotocol_cpp/ws_protocol.hh)")

# Board -> Chip, Katalog-Board (model/catalog.xml), Name des Ziels, Platz fuer den Heap der Apps
if(SENSACT_BOARD STREQUAL "sensactup02")
    set(_chip stm32f103)
    set(_catalog_board SensactUp02)
    set(SENSACT_TARGET sensact_f103)
    set(_heap_bytes 8192)
elseif(SENSACT_BOARD STREQUAL "sensacths08")
    set(_chip stm32f407)
    set(_catalog_board SensactHs08)
    set(SENSACT_TARGET sensact_f407)
    set(_heap_bytes 32768)
else()
    message(FATAL_ERROR "SENSACT_BOARD '${SENSACT_BOARD}' unbekannt: mit einem Preset konfigurieren (cmake --list-presets)")
endif()
if(NOT RTOS_CHIP STREQUAL _chip)
    message(FATAL_ERROR "Board ${SENSACT_BOARD} hat den ${_chip}, das Preset setzt RTOS_CHIP=${RTOS_CHIP}")
endif()

project(sensact_stm32_firmware LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

get_filename_component(SENSACT_REPO_DIR "${CMAKE_SOURCE_DIR}/../.." ABSOLUTE)
set(APPMODEL_DIR "${SENSACT_REPO_DIR}/espidf-components/sensact-applicationmodel")
set(STATION_DIR "${CMAKE_SOURCE_DIR}/generated/${SENSACT_NODE}")
set(STATION_CONFIG "${STATION_DIR}/station_config.bin")
set(STATION_NUMBER_FILE "${STATION_DIR}/station_number.txt")
set(STATION_BOARD_FILE "${STATION_DIR}/board.txt")

if(SENSACT_NODE STREQUAL "")
    message(FATAL_ERROR "SENSACT_NODE fehlt: mit einem Preset konfigurieren (cmake --list-presets)")
endif()
foreach(_f "${RTO5S_DIR}/CMakeLists.txt" "${ESPIDF_COMPONENTS_DIR}/common/include/common.hh"
           "${SENSACT_GENERATED_DIR}/sensact_model/common/parseCommand.inc"
           "${SENSACT_GENERATED_DIR}/wsprotocol_cpp/ws_protocol.hh" "${STATION_CONFIG}" "${STATION_NUMBER_FILE}"
           "${STATION_BOARD_FILE}")
    if(NOT EXISTS "${_f}")
        message(FATAL_ERROR "${_f} fehlt. rto5s/espidf-components neben sensact auschecken bzw. zuerst den Builder "
                            "laufen lassen: GenerateCanStationFiles --model <Haus> --nodeId ${SENSACT_NODE}")
    endif()
endforeach()

file(STRINGS "${STATION_NUMBER_FILE}" SENSACT_NODE_NUMBER LIMIT_COUNT 1)
if(NOT SENSACT_NODE_NUMBER MATCHES "^[0-9]+$" OR SENSACT_NODE_NUMBER GREATER 254)
    message(FATAL_ERROR "${STATION_NUMBER_FILE}: Stationsnummer 1..254 erwartet, gefunden '${SENSACT_NODE_NUMBER}'")
endif()
file(STRINGS "${STATION_BOARD_FILE}" _station_board LIMIT_COUNT 1)
if(NOT _station_board STREQUAL _catalog_board)
    message(FATAL_ERROR "${SENSACT_NODE} ist im Hausmodell ein ${_station_board}, das Preset baut fuer ${_catalog_board} "
                        "(SENSACT_BOARD=${SENSACT_BOARD})")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${STATION_NUMBER_FILE}" "${STATION_BOARD_FILE}")

# Flash ab 0x0800'4000 (davor der Bootloader), Image-Kopf hinter der Vektortabelle (+0x100 / +0x200)
include(cmake/linker_script.cmake)
sensact_linker_script("${CMAKE_BINARY_DIR}/${SENSACT_TARGET}_app.ld" FIRMWARE ${_chip})
string(TOUPPER "${_chip}" _chip_upper)
set(RTOS_${_chip_upper}_LINKER_SCRIPT "${CMAKE_BINARY_DIR}/${SENSACT_TARGET}_app.ld")

set(RTOS_SSH OFF)
add_subdirectory(${RTO5S_DIR} rto5s EXCLUDE_FROM_ALL)

rtos_add_firmware(${SENSACT_TARGET}
    SOURCES
        src/main.cpp
        src/app_host.cpp
        src/heap.cpp
        src/log.cpp
        src/board/${SENSACT_BOARD}.cpp
        # die Apps der ESP32-Basis (ohne Sound, Milight, Fingerprint, Jalousie-Timer: SENSACT_WITHOUT_...)
        ${APPMODEL_DIR}/cApplications.cc
        ${APPMODEL_DIR}/station_config.cc
        ${APPMODEL_DIR}/apps/blind.cc
        ${APPMODEL_DIR}/apps/lightbarrier.cc
        ${APPMODEL_DIR}/apps/node.cc
        ${APPMODEL_DIR}/apps/onoff.cc
        ${APPMODEL_DIR}/apps/rgbw.cc
        ${APPMODEL_DIR}/apps/rgbindicator.cc
        ${APPMODEL_DIR}/apps/singlepwm.cc
        ${ESPIDF_COMPONENTS_DIR}/common/common.cc
    LIBRARIES rtos_${_chip})

# Diagnose: jede Flanke des Drehgebers E1 auf die Konsole (src/encoder_trace.hpp), nur zum Messen (sensactUp)
option(SENSACT_ENCODER_TRACE "Flanken des Drehgebers E1 protokollieren (Diagnose, sensactUp)" OFF)
if(SENSACT_ENCODER_TRACE)
    if(NOT SENSACT_BOARD STREQUAL "sensactup02")
        message(FATAL_ERROR "SENSACT_ENCODER_TRACE gibt es nur fuer den sensactUp (Drehgeber E1)")
    endif()
    target_sources(${SENSACT_TARGET} PRIVATE src/encoder_trace.cpp)
    target_compile_definitions(${SENSACT_TARGET} PRIVATE SENSACT_ENCODER_TRACE)
endif()

target_include_directories(${SENSACT_TARGET} PRIVATE
    # Ersatz-Header ZUERST: sie verdecken den gleichnamigen ESP-IDF-Header (common-esp32.hh).
    # Das Log ist rto5s selbst (rtos/log/log.hpp, Sink in src/log.cpp).
    src/stubs
    src
    boot
    ${APPMODEL_DIR}
    ${APPMODEL_DIR}/apps
    ${SENSACT_GENERATED_DIR}/sensact_model
    ${SENSACT_GENERATED_DIR}
    ${SENSACT_REPO_DIR}/espidf-components/sensactcommon
    ${SENSACT_REPO_DIR}/espidf-components/sensact-hal
    ${SENSACT_REPO_DIR}/espidf-components/sensact-middleware
    ${ESPIDF_COMPONENTS_DIR}/common/include
    ${ESPIDF_COMPONENTS_DIR}/errorcodes/include
    ${ESPIDF_COMPONENTS_DIR}/led)
target_compile_definitions(${SENSACT_TARGET} PRIVATE
    SENSACT_WITHOUT_SOUND SENSACT_WITHOUT_FINGERPRINT SENSACT_WITHOUT_MILIGHT SENSACT_WITHOUT_BLINDSTIMER SENSACT_WITHOUT_PVINVERTER
    SENSACT_HEAP_BYTES=${_heap_bytes}
    SENSACT_CHIP_${_chip_upper}
    SENSACT_BOARD_HEADER="board/${SENSACT_BOARD}.hpp"
    SENSACT_NODE_NAME="${SENSACT_NODE}"
    SENSACT_NODE_NUMBER=${SENSACT_NODE_NUMBER})
target_compile_options(${SENSACT_TARGET} PRIVATE -Wall -Wextra -Wno-unused-parameter "--embed-dir=${STATION_DIR}")
set_source_files_properties(src/main.cpp PROPERTIES OBJECT_DEPENDS "${STATION_CONFIG}")

# Laenge, CRC32 und Bauzeit in den Image-Kopf (nach dem .bin von rtos_add_firmware): das .bin ist das
# Paket, das tools/sensact_f103_flash.py ueber CAN sendet; denselben Kopf auch ins .elf
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_custom_command(TARGET ${SENSACT_TARGET} POST_BUILD
    COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/sensact_f103_flash.py seal
            $<TARGET_FILE_DIR:${SENSACT_TARGET}>/${SENSACT_TARGET}.bin --elf $<TARGET_FILE:${SENSACT_TARGET}>
            --objcopy ${CMAKE_OBJCOPY}
    VERBATIM)
