
idf_component_register(
    SRCS "journal_plugin.cc" "node_applicationhost.cc" "model_node.cc" "main.cc"
    # ../../sensact_firmware_f103/boot: Protokoll und Sende-Automat fuer das Flashen der F103-Stationen
    # (node_f103flasher.hh), dieselben Dateien wie Bootloader und Host-Tests dort
    INCLUDE_DIRS "." "hal/${HAL_DIR}" "${GENERATED_DIR}" "../../sensact_firmware_f103/boot"
    REQUIRES "sensact-applicationmodel" "sensact-middleware" "espidf-component-webmanager" "adc_buttons_and_encoder" "audio" "common" "ethernet" "errorcodes" "hoymiles" "i2c" "i2c_sensor" "led" "max98357" "milight" "ns4168" "nrf24" "pca9555" "pca9685" "ringtones" "rotenc" "tas580x" "lcd_spi_16bpp" "lcd_common" "fatfs" "esp_http_server" "esp_driver_twai" "esp_driver_gpio" "esp_driver_uart" "esp_driver_mcpwm" "mbedtls"
    EMBED_FILES "${GENERATED_DIR}/maintenance/index.compressed.br"
    EMBED_TXTFILES "${BOARD_DIRECTORY}/certificates/esp32.pem.crt" "${BOARD_DIRECTORY}/certificates/esp32.pem.key" "${USERPROFILE}/OneDrive - HSOS/certificates/rootCA.pem.crt"
)

littlefs_create_partition_image(storage ../littlefs_filesystem FLASH_IN_PROJECT)