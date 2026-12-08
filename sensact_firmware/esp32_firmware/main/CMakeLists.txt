
idf_component_register(
    SRCS "journal_plugin.cc" "node_applicationhost.cc" "model_node.cc" "main.cc"
    # ../../stm32_firmware/boot: Protokoll und Sende-Automat fuer das Flashen der CAN-Bus-Stationen
    # (node_canflasher.hh), dieselben Dateien wie Bootloader und Host-Tests dort
    INCLUDE_DIRS "." "hal/${HAL_DIR}" "${GENERATED_DIR}" "../../stm32_firmware/boot"
    REQUIRES "sensact-applicationmodel" "sensact-middleware" "espidf-component-webmanager" "adc_buttons_and_encoder" "audio" "common" "ethernet" "errorcodes" "hoymiles" "i2c" "i2c_sensor" "led" "max98357" "milight" "ns4168" "nrf24" "pca9555" "pca9685" "ringtones" "rotenc" "tas580x" "lcd_spi_16bpp" "lcd_common" "fatfs" "esp_http_server" "esp_driver_twai" "esp_driver_gpio" "esp_driver_uart" "esp_driver_mcpwm" "mbedtls" "esp_wifi" "lwip" "nvs_flash" "esp_timer"
    # pwa/: Sensact-Logo als Icons der installierbaren mobilen Bedienung (pwa/pwa_routes.hh, erzeugt von pwa/make_icons.py)
    EMBED_FILES "${GENERATED_DIR}/maintenance/index.compressed.br" "pwa/sensact-192.png" "pwa/sensact-512.png" "pwa/sensact-maskable-512.png"
    EMBED_TXTFILES "${BOARD_DIRECTORY}/certificates/esp32.pem.crt" "${BOARD_DIRECTORY}/certificates/esp32.pem.key" "${USERPROFILE}/OneDrive - HSOS/certificates/rootCA.pem.crt"
)

littlefs_create_partition_image(storage ../littlefs_filesystem FLASH_IN_PROJECT)