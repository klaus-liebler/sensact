#pragma once
// Adapter fuer ESP-IDF: die Log-API von rto5s (rtos/log/log.hpp, Makros RTOS_LOG_<LEVEL>) auf
// ESP_LOGx. Der gemeinsame Sensact-Code (Apps, Middleware, Stationsfirmware) loggt nur ueber
// RTOS_LOG_*; auf dem STM32F103 ist das rto5s selbst, auf den ESP32-Stationen dieser Adapter.
// Ausgabe und Filter bleiben die von ESP-IDF (UART, FirmwareLogPlugin im Browser,
// esp_log_level_set). Als Tag steht der Dateiname, wie rto5s ihn auch zeigt.
//
// Nur ESP-IDF legt dieses Verzeichnis in den Include-Pfad (sensactcommon/CMakeLists.txt); F103
// und Host-Tests nehmen das echte rto5s.
#include <esp_log.h>

#define RTOS_LOG_TRACE(format, ...) ESP_LOGV(__FILE_NAME__, format __VA_OPT__(, ) __VA_ARGS__)
#define RTOS_LOG_DEBUG(format, ...) ESP_LOGD(__FILE_NAME__, format __VA_OPT__(, ) __VA_ARGS__)
#define RTOS_LOG_INFO(format, ...) ESP_LOGI(__FILE_NAME__, format __VA_OPT__(, ) __VA_ARGS__)
#define RTOS_LOG_WARN(format, ...) ESP_LOGW(__FILE_NAME__, format __VA_OPT__(, ) __VA_ARGS__)
#define RTOS_LOG_ERROR(format, ...) ESP_LOGE(__FILE_NAME__, format __VA_OPT__(, ) __VA_ARGS__)
#define RTOS_LOG_FATAL(format, ...) ESP_LOGE(__FILE_NAME__, format __VA_OPT__(, ) __VA_ARGS__)
