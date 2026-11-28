#pragma once
#include <rtos/log/log.hpp>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <memory>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/twai.h"
#include "driver/gpio.h"
#include "sdkconfig.h"
#include <common.hh>
namespace CANMONITOR
{
   
    constexpr twai_filter_config_t f_config  = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    class iCanmonitorHandler{
        public:
        virtual void HandleCanMessageReceived(uint32_t messageId, uint8_t data[8], size_t dataLen)=0;
    };


    class M
    {
    private:

        iCanmonitorHandler* handler;
     
        static void static_task(void *args)
        {
            M *myself = static_cast<M *>(args);
            myself->task();
        }

        void task()
        {      
            RTOS_LOG_INFO("Start Can Receive");
            while (true) {
                twai_message_t rx_msg;
                ESP_ERROR_CHECK(twai_receive(&rx_msg, portMAX_DELAY));
                this->handler->HandleCanMessageReceived(rx_msg.identifier, rx_msg.data, rx_msg.data_length_code);
            }
        }

    public:
        M(iCanmonitorHandler* handler) :handler(handler) {}
        
        void Begin(const twai_timing_config_t* t_config, const twai_general_config_t* g_config)
        {
            //Install and start TWAI driver
            ESP_ERROR_CHECK(twai_driver_install(g_config, t_config, &f_config));
            ESP_ERROR_CHECK(twai_start());
            RTOS_LOG_INFO("Can Driver installed and started");
            xTaskCreatePinnedToCore(M::static_task, "TWAI_rx", 4096, this, 6, nullptr, tskNO_AFFINITY);
            return;
        }
    };

}