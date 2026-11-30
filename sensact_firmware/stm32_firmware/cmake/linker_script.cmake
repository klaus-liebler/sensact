# Linker-Skript fuer Bootloader bzw. Firmware aus dem des Chips (rto5s port/<chip>/<chip>.ld), damit
# Abschnitte, Pruefungen und Symbole dort gepflegt bleiben. Aufteilung: boot/boot_protocol.hpp.
#
#   sensact_linker_script(<Ausgabe> BOOTLOADER | FIRMWARE <chip>)      chip: stm32f103 | stm32f407
#
# BOOTLOADER: Flash ab 0x0800'0000, 16 KB (F103: 16 Seiten zu 1 KB; F407: Sektor 0).
# FIRMWARE:   Flash ab 0x0800'4000 bis zum Ende (F103 112 KB; F407 Sektoren 1..7, 496 KB), der
#             Image-Kopf (Abschnitt .app_header) fest hinter der Vektortabelle: F103 bei +0x100
#             (59 Vektoren, 236 Byte), F407 bei +0x200 (98 Vektoren, 392 Byte).
function(sensact_linker_script out kind chip)
    if(chip STREQUAL "stm32f103")
        set(_src "${RTO5S_DIR}/port/stm32f103/stm32f103xb.ld")
        set(_flash_kib 128)
        set(_align 256)
        set(_header 0x100)
    elseif(chip STREQUAL "stm32f407")
        set(_src "${RTO5S_DIR}/port/stm32f407/stm32f407xe.ld")
        set(_flash_kib 512)
        set(_align 512)
        set(_header 0x200)
    else()
        message(FATAL_ERROR "sensact_linker_script: Chip '${chip}' unbekannt (stm32f103 | stm32f407)")
    endif()
    file(READ "${_src}" _ld)
    set(_memory "FLASH   (rx)  : ORIGIN = 0x08000000, LENGTH = ${_flash_kib}K")
    string(FIND "${_ld}" "${_memory}" _at)
    if(_at EQUAL -1)
        message(FATAL_ERROR "${_src}: MEMORY-Zeile '${_memory}' nicht gefunden - cmake/linker_script.cmake anpassen")
    endif()
    if(kind STREQUAL "BOOTLOADER")
        string(REPLACE "${_memory}" "FLASH   (rx)  : ORIGIN = 0x08000000, LENGTH = 16K" _ld "${_ld}")
    elseif(kind STREQUAL "FIRMWARE")
        math(EXPR _app_kib "${_flash_kib} - 16")
        string(REPLACE "${_memory}" "FLASH   (rx)  : ORIGIN = 0x08004000, LENGTH = ${_app_kib}K" _ld "${_ld}")
        set(_vectors "  .isr_vector : ALIGN(${_align})\n  {\n    KEEP(*(.isr_vector))\n  } > FLASH\n")
        string(FIND "${_ld}" "${_vectors}" _at)
        if(_at EQUAL -1)
            message(FATAL_ERROR "${_src}: Abschnitt .isr_vector nicht wie erwartet - cmake/linker_script.cmake anpassen")
        endif()
        string(REPLACE "${_vectors}" "${_vectors}
  /* sensact: Image-Kopf fuer den Bootloader (boot/boot_protocol.hpp, AppHeader) */
  .app_header ORIGIN(FLASH) + ${_header} :
  {
    KEEP(*(.app_header))
  } > FLASH
  ASSERT(ADDR(.isr_vector) == ORIGIN(FLASH), \"vector table must start the image\")
  ASSERT(SIZEOF(.isr_vector) <= ${_header}, \"vector table overlaps the image header\")
  ASSERT(SIZEOF(.app_header) == 56, \"exactly one AppHeader in .app_header\")
" _ld "${_ld}")
    else()
        message(FATAL_ERROR "sensact_linker_script: BOOTLOADER oder FIRMWARE")
    endif()
    file(CONFIGURE OUTPUT "${out}" CONTENT "/* erzeugt aus ${_src} (cmake/linker_script.cmake) */\n${_ld}" @ONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_src}")
endfunction()
