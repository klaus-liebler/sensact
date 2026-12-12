# ESP-IDF-Projekt der ESP32-Stationen. Builder, Modell, generated/, web/ und docs/ liegen eine Ebene
# hoeher (sensact_firmware/), die CAN-Bus-Stationen (STM32) in ../stm32_firmware.
cmake_minimum_required(VERSION 3.30)
set(PROJECT_VER "0.0.0.1")

set(GENERATED_DIR "${CMAKE_CURRENT_LIST_DIR}/../generated/")
set(USERPROFILE $ENV{USERPROFILE})

set(EXTRA_COMPONENT_DIRS "C:/repos/espidf-components" "${CMAKE_CURRENT_LIST_DIR}/../../espidf-components" "C:/repos/espidf-components-lcd" "C:/repos/espidf-component-webmanager")

file(READ "${GENERATED_DIR}/cmake/config.json" config_json)
# Neu konfigurieren, sobald der Builder eine andere config.json schreibt (anderes Board/andere Station):
# sonst blieben NODE_ID, HAL_DIR (Include-Pfad der Board-Initialisierung) usw. aus dem vorherigen
# Konfigurieren stehen, und die Firmware wuerde mit der Board-Init des zuletzt gebauten Boards gebaut.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${GENERATED_DIR}/cmake/config.json")
string(JSON SENSACT_NODE_NAME GET "${config_json}" SENSACT_NODE_NAME)
string(JSON SENSACT_MODEL_NAME GET "${config_json}" SENSACT_MODEL_NAME)
string(JSON SENSACT_MODEL_CREATION_DT GET "${config_json}" SENSACT_MODEL_CREATION_DT)
string(JSON SENSACT_MODEL_CREATION_DT_STRING GET "${config_json}" SENSACT_MODEL_CREATION_DT_STRING)
string(JSON NODE_ID GET "${config_json}" NODE_ID)
# Board-Initialisierung je Board-TYP (main/hal/<HAL_DIR>/board_init.hh), nicht je Station
string(JSON HAL_DIR GET "${config_json}" HAL_DIR)
string(JSON HOSTNAME GET "${config_json}" HOSTNAME)
string(JSON BOARD_NAME GET "${config_json}" BOARD_NAME)
string(JSON BOARD_VERSION GET "${config_json}" BOARD_VERSION)
string(JSON BOARD_MAC GET "${config_json}" BOARD_MAC)
string(JSON APP_NAME GET "${config_json}" APP_NAME)
string(JSON APP_VERSION GET "${config_json}" APP_VERSION)
string(JSON CREATION_DT GET "${config_json}" CREATION_DT)
string(JSON CREATION_DT_STR GET "${config_json}" CREATION_DT_STR)
string(JSON GIT_SHORT_HASH GET "${config_json}" GIT_SHORT_HASH)
string(JSON BANNER GET "${config_json}" BANNER)
string(JSON BOARD_DIRECTORY GET "${config_json}" BOARD_DIRECTORY)

message(STATUS "Build for BOARD:${BOARD_NAME}, SENSACT_NODE_NAME:${SENSACT_NODE_NAME}, MAC:${BOARD_MAC}")

# Chip, Flash-Groesse und PSRAM-Anbindung kommen vom physischen Board (board_info.json im
# Board-Archiv), der Builder schreibt sie vor jedem Firmware-Build nach generated/cmake/sdkconfig.board
# (s. WriteBoardSdkconfig in builder/Program.cs). sdkconfig.defaults enthaelt sie deshalb nicht.
set(BOARD_SDKCONFIG "${GENERATED_DIR}/cmake/sdkconfig.board")
if(NOT EXISTS "${BOARD_SDKCONFIG}")
    message(FATAL_ERROR "${BOARD_SDKCONFIG} fehlt -- die Firmware ueber den Builder bauen (BuildFirmware), er schreibt Chip, Flash und PSRAM des Boards dorthin.")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${BOARD_SDKCONFIG}")
set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults;${BOARD_SDKCONFIG}")
file(STRINGS "${BOARD_SDKCONFIG}" board_sdkconfig_lines REGEX "^(CONFIG_|# CONFIG_.* is not set$)")
string(REGEX MATCH "CONFIG_IDF_TARGET=\"([a-z0-9]+)\"" _ "${board_sdkconfig_lines}")
set(IDF_TARGET "${CMAKE_MATCH_1}")
# Defaults wirken nur fuer Werte, die in der vorhandenen sdkconfig noch fehlen. Widerspricht sie dem
# Board (anderer PSRAM-Modus, andere Flash-Groesse, anderer Chip), wird sie aus den Defaults neu erzeugt.
# Ebenso, wenn sdkconfig.defaults juenger ist: sonst blieben geaenderte Defaults ohne Wirkung.
set(SDKCONFIG_FILE "${CMAKE_CURRENT_LIST_DIR}/sdkconfig")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults")
if(EXISTS "${SDKCONFIG_FILE}" AND "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults" IS_NEWER_THAN "${SDKCONFIG_FILE}")
    message(WARNING "sdkconfig.defaults ist juenger als sdkconfig -- sdkconfig wird neu erzeugt.")
    file(REMOVE "${SDKCONFIG_FILE}")
endif()
if(EXISTS "${SDKCONFIG_FILE}")
    file(STRINGS "${SDKCONFIG_FILE}" current_sdkconfig_lines)
    foreach(line IN LISTS board_sdkconfig_lines)
        if(NOT line IN_LIST current_sdkconfig_lines)
            message(WARNING "sdkconfig passt nicht zum Board (fehlt: \"${line}\") -- wird aus sdkconfig.defaults und ${BOARD_SDKCONFIG} neu erzeugt.")
            file(REMOVE "${SDKCONFIG_FILE}")
            break()
        endif()
    endforeach()
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sensact_firmware)