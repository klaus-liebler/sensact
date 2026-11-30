#pragma once
#include <rtos/log/log.hpp>
#include "hal_ESP32.hh"
#include <audioplayer.hh>
#include <tas580x.hh>
#include <driver/spi_master.h>
#include <driver/ledc.h>
#include <ethernet.hh>
#include <i2c.hh>
#include <adc_buttons.hh>
#include <messagecodes.hh>
#include <buzzer.hh>
#include <logger.hh>
#define TAG "HAL"



namespace sensact::hal::SensactHsNano3
{
    constexpr gpio_num_t MON{GPIO_NUM_1};
    constexpr gpio_num_t SW_PIN{GPIO_NUM_2};
    constexpr gpio_num_t RS485_DE{GPIO_NUM_3};

    constexpr int AMP_I2S_PORT{I2S_NUM_0};
    constexpr gpio_num_t AMP_I2S_DATA{GPIO_NUM_4};
    constexpr gpio_num_t AMP_I2S_SCLK{GPIO_NUM_5};
    constexpr gpio_num_t AMP_I2S_LRCLK{GPIO_NUM_6};
    constexpr gpio_num_t AMP_POWERDOWN{GPIO_NUM_39};
    
    constexpr gpio_num_t CAN_TX{GPIO_NUM_7};
    constexpr gpio_num_t CAN_RX{GPIO_NUM_15};
    
    constexpr spi_host_device_t LCD_SPI_HOST{SPI3_HOST};
    constexpr ledc_timer_t LCD_TIMER{LEDC_TIMER_0};
    constexpr int LCD_INTR_FLAGS{ESP_INTR_FLAG_LEVEL3};
    constexpr gpio_num_t LCD_SCLK{GPIO_NUM_8};
    constexpr gpio_num_t LCD_RS{GPIO_NUM_9};
    constexpr gpio_num_t LCD_MOSI{GPIO_NUM_18};
    constexpr gpio_num_t LCD_BACKLIGHT{GPIO_NUM_46};
    constexpr ledc_timer_t BUZZER_TIMER{LEDC_TIMER_2};
    constexpr ledc_channel_t BUZZER_CHANNEL{LEDC_CHANNEL_0}; 
    constexpr gpio_num_t LCD_BUZZER{GPIO_NUM_45};
    constexpr gpio_num_t LCD_CS{GPIO_NUM_48};

    constexpr spi_host_device_t ETH_SPI_HOST{SPI2_HOST};
    constexpr int ETH_INTR_FLAGS{ESP_INTR_FLAG_LEVEL2};
    constexpr gpio_num_t ETH_CS{GPIO_NUM_10};
    constexpr gpio_num_t ETH_MOSI{GPIO_NUM_11};
    constexpr gpio_num_t ETH_CLK{GPIO_NUM_12};
    constexpr gpio_num_t ETH_MISO{GPIO_NUM_13};
    constexpr gpio_num_t ETH_INT{GPIO_NUM_14};
    constexpr gpio_num_t ETH_RESET{GPIO_NUM_21};

    constexpr gpio_num_t RS485_RO{GPIO_NUM_16};
    constexpr gpio_num_t RS485_DIO{GPIO_NUM_17};

    constexpr gpio_num_t USB_DP{GPIO_NUM_20};
    constexpr gpio_num_t USB_DM{GPIO_NUM_19};

    //constexpr gpio_num_t U0TXD{GPIO_NUM_43};
    //constexpr gpio_num_t U0RXD{GPIO_NUM_44};

    constexpr gpio_num_t RF24_CS{GPIO_NUM_47};
    constexpr gpio_num_t RF24_MISO{GPIO_NUM_35};

    constexpr gpio_num_t ANALOG_OUT_A{GPIO_NUM_40};
    constexpr gpio_num_t ANALOG_OUT_B{GPIO_NUM_36};

    constexpr i2c_port_t I2C_INTERNAL_IDF{I2C_NUM_0};
    constexpr uint8_t I2C_INTERNAL{0};
    constexpr gpio_num_t I2C_INTERNAL_SCL{GPIO_NUM_42};
    constexpr gpio_num_t I2C_INTERNAL_SDA{GPIO_NUM_41};

    constexpr i2c_port_t I2C_EXTERNAL_IDF{I2C_NUM_1};
    constexpr uint8_t I2C_EXTERNAL{1};
    constexpr gpio_num_t I2C_EXTERNAL_SCL{GPIO_NUM_38};
    constexpr gpio_num_t I2C_EXTERNAL_SDA{GPIO_NUM_37};

    constexpr std::array<gpio_num_t, 3U> INTERRUPT_LINES{GPIO_NUM_NC, GPIO_NUM_NC,GPIO_NUM_NC,};

    class cHAL : public sensact::hal::cESP32
    {
    protected:
        // Analoge Verstaerkung des TAS5805M fuer dieses Board: 16 = -8 dB (AGAIN, s. tas580x.hh) - so
        // laeuft die Tuerklingel seit jeher; nur aendern, wenn Netzteil oder Lautsprecher getauscht werden.
        using Amplifier = TAS580x::M<16>;
        Amplifier *tas580x;
        AudioPlayer::Player *mp3player;
        BUZZER::M *rtp;
        i2c::iI2CBus_Impl i2c_busses[2]{};
        const char* hostname;
        uint8_t volume_0mute_255max{207}; // Startwert, SetVolume-Skala (0,25 dB je Schritt): -12 dB

    public:
        cHAL(const char* hostname, temperature_sensor_handle_t tempHandle):hostname(hostname){
            temp_handle=tempHandle;
        }

        ErrorCode Setup() override
        {
            i2c_busses[I2C_EXTERNAL].Init(I2C_EXTERNAL_IDF, I2C_EXTERNAL_SCL, I2C_EXTERNAL_SDA);
            i2c_busses[I2C_INTERNAL].Init(I2C_INTERNAL_IDF, I2C_INTERNAL_SCL, I2C_INTERNAL_SDA);
            gpio_set_level(LCD_BUZZER, 0);
            gpio_set_direction(LCD_BUZZER, GPIO_MODE_OUTPUT);
            //Hinweis: Das W5500 kommt faktisch auch ohne die Reset-Leitung aus. In einer Zukünftigen Version könnte deshalb ETH_RESET anders verwendet werden
            // esp_netif_init()/esp_event_loop_create_default() sind an dieser Stelle (vor
            // webmanager::M::Begin() in main.cc) noch NICHT aufgerufen worden -- initETH_W5500 muss
            // das hier selbst tun (false), sonst crasht esp_netif_attach() mit EXCVADDR=0.
            ETHERNET::initETH_W5500(false, ETH_SPI_HOST, ETH_MISO, ETH_MOSI, ETH_CLK, SPI_MASTER_FREQ_20M, ETH_CS, GPIO_NUM_NC, ETH_INT, 1, ETH_INTR_FLAGS, hostname);
            // Ctor-Reihenfolge ist (power_down, mclk, bck, ws, data) -- MCLK wird hier nicht
            // verwendet (GPIO_NUM_NC), die drei echten I2S-Leitungen sind SCLK=bck, LRCLK=ws,
            // DATA=data. Vorher fehlte das mclk-Argument, wodurch sich alles um eine Position
            // verschoben hatte und die eigentliche Datenleitung auf GPIO_NUM_NC (unbenutzt) landete.
            tas580x = new Amplifier(&i2c_busses[I2C_INTERNAL], TAS580x::ADDR7bit::DVDD_4k7, AMP_POWERDOWN, GPIO_NUM_NC, AMP_I2S_SCLK, AMP_I2S_LRCLK, AMP_I2S_DATA, volume_0mute_255max);
            tas580x->Init();
            mp3player = new AudioPlayer::Player(tas580x);
            // mp3player->Loop() blocking-writes PCM to the I2S codec and must not run on the
            // shared NodemasterTask (CAN-bus + app logic, 100ms cycle) -- doing so caused heap
            // corruption (buffer under/overrun while another task's 100ms cycle raced the I2S
            // write). Give it its own dedicated task instead, same as labathome_firmware's
            // proven-good AudioLoop/audioTask config (32KB stack, prio 8, pinned to core 1,
            // Loop() called every 20ms).
            xTaskCreatePinnedToCore([](void *p){
                    AudioPlayer::Player *player = (AudioPlayer::Player*)p;
                    while (true){
                        player->Loop();
                        vTaskDelay(pdMS_TO_TICKS(20));
                    }
                }, "audioTask", 8192 * 4, mp3player, 8, nullptr, 1);

            rtp = new BUZZER::M(BUZZER_CHANNEL, BUZZER_TIMER);
            rtp->Begin(LCD_BUZZER);

            //I2C::Discover(I2C_EXTERNAL_IDF);
            this->SetupCAN(CAN_TX, CAN_RX);
            //LCD::InitLCD(LCD_SPI_HOST, LCD_MOSI, LCD_SCLK, SPI_MASTER_FREQ_20M, LCD_CS, GPIO_NUM_NC, LCD_RS, LCD_BACKLIGHT, 135, 52, 240, 40, LCD_TIMER, LCD_INTR_FLAGS);
            AdcButtons::InitAdcButtons(SW_PIN);

            // BUZZER::RINGTONE_SONG ist nur vorwaertsdeklariert (Definition liegt in songs.hh.inc,
            // privat in buzzer.cc eingebunden) -- von aussen nur ueber den Index erreichbar. Index 1
            // = POSITIVE (s. RINGTONE_SOUNDS/enum-Reihenfolge in songs.hh.inc).
            rtp->PlaySong((uint32_t)1);
            return ErrorCode::OK;
        }
        i2c::iI2CBus* GetI2CBus(uint8_t portIndex) override{
            return &i2c_busses[portIndex % 2];
        }

        ErrorCode HardwareTest() override
        {
            return ErrorCode::OK;
        }
        ErrorCode AfterAppLoop() override
        {
            rtp->Loop();
            return ErrorCode::OK;
        }

        ErrorCode BeforeAppLoop() override
        {
            return ErrorCode::OK;
        }

        ErrorCode StageRGBLed(uint8_t index, CRGB color) override
        {
            return ErrorCode::FUNCTION_NOT_AVAILABLE;
        }

        ErrorCode StageUnColorizeAllRGBLed() override
        {
            return ErrorCode::FUNCTION_NOT_AVAILABLE;
        }

        ErrorCode CommitRGBLed() override
        {
            return ErrorCode::FUNCTION_NOT_AVAILABLE;
        }

        ErrorCode GetRotaryEncoderValue(eRotaryEncoder re, uint16_t &value, bool &isPressed) override
        {
            value=0;
            isPressed=false;
            return ErrorCode::FUNCTION_NOT_AVAILABLE;
        }

        ErrorCode PlayMP3(uint8_t volume0_255, const uint8_t *buf, size_t len) override
        {
            ErrorCode err = mp3player->PlayMP3({buf, len}, volume0_255, true);
            if (err != ErrorCode::OK)
            {
                RTOS_LOG_ERROR("mp3player->PlayMP3 raised error %s", ErrorCodeStr[(int)err]);
            }
            return err;
        }

        ErrorCode IsPlayingMP3(bool& isPlaying) override{
            isPlaying= mp3player->IsEmittingSamples();
            return ErrorCode::OK;
        }

        ErrorCode PlayRTTTL(uint8_t volume0_255, const uint8_t *buf, size_t len) override
        {
            return ErrorCode::FUNCTION_NOT_AVAILABLE;
        }

        ErrorCode PlayNotes(const BUZZER::Note *note) override{
            rtp->PlayNotes(note);
            return ErrorCode::OK;
        }

        ErrorCode StopSound() override
        {
            ErrorCode err = mp3player->Stop();
            if (err != ErrorCode::OK)
            {
                RTOS_LOG_ERROR("mp3player->Stop raised error %s", ErrorCodeStr[(int)err]);
            }
            return err;
        }
    };
}
#undef TAG