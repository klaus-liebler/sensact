#pragma once
// Board-Initialisierung fuer den Board-Typ SensactUpControl (model/catalog.xml): Tuersteuerung mit
// Fingerabdruckleser. Der Leser wird mit der ersten Fingerprint-App der Stationskonfiguration verbunden.
#include <rtos/log/log.hpp>
#include "../board_init_interface.hh"
#include "../hal_sensactUpControl.hh"
#include <r503pro_manager.hh>
#include <timeseries.hh>
#include <scheduler.hh>
#include <apps/fingerprint.hh>
#include <apps/pvinverter.hh>
#include <cApplications.hh>
#include <nrf24.hh>
#include <hoymiles_manager.hh>
#include <hoymiles_webmanager_plugin.hh>
#include <esp_mac.h>

// Echter globaler (nicht namespace-gebundener) Scope noetig: fingerprint_webmanager_sensact_
// adapter.hh referenziert diese Konstante unqualifiziert, genau wie main.ccs eigenes
// NVS_PARTITION_NAME -- muss deshalb VOR diesem Include in Sichtweite sein.
constexpr const char* NVS_FINGER_NAME_2_FINGER_INDEX_NAMESPACE{"finger"};
constexpr const char* NVS_FINGER_INDEX_2_ACTION_INDEX_NAMESPACE{"finger_act"};
constexpr const char* NVS_FINGER_INDEX_2_SCHEDULER_NAME_NAMESPACE{"finger_sched"};
constexpr const char* NVS_SCHEDULER_NAMESPACE{"scheduler"};

#include <fingerprint/fingerprint_webmanager_sensact_adapter.hh>
#include <journal_plugin.hh>

namespace sensact {

// Verteilt jede Abfrage des Hoymiles-Wechselrichters an Konsole, Web-Plugin und die App (cPvInverter
// kennt kein ESP-IDF, s. sensact-applicationmodel/host_test).
class HoymilesFanOut : public hoymiles::iHoymilesListener {
    sensact::apps::cPvInverter* app;
    hoymiles::WebmanagerPlugin* web;
    bool lastReachable{false};
public:
    HoymilesFanOut(sensact::apps::cPvInverter* app, hoymiles::WebmanagerPlugin* web) : app(app), web(web) {}
    void OnLiveDataUpdated(const hoymiles::HoymilesLiveData& d) override
    {
        if (d.Reachable)
        {
            RTOS_LOG_INFO("PV: %.0f W AC (%.0f W DC: %.0f/%.0f/%.0f/%.0f W), %.0f Wh heute, %.1f kWh gesamt, %.1f C, %.1f V %.2f Hz",
                          d.Ac.PacW, d.Totals.PdcW, d.Dc[0].PdcW, d.Dc[1].PdcW, d.Dc[2].PdcW, d.Dc[3].PdcW,
                          d.Totals.YieldDayWh, d.Totals.YieldTotalKwh, d.Totals.TemperatureC, d.Ac.UacV, d.Ac.FrequencyHz);
        }
        else if (lastReachable)
        {
            RTOS_LOG_WARN("PV: Wechselrichter antwortet nicht mehr (letzte Daten vor %lu ms)", (unsigned long)d.DataAgeMs);
        }
        lastReachable = d.Reachable;
        app->Update(d.Reachable, d.Producing, d.Ac.PacW, d.Totals.YieldDayWh, d.Totals.YieldTotalKwh, d.Totals.TemperatureC);
        web->OnLiveDataUpdated(d);
    }
};

class BoardInit : public IBoardInit {
private:
    sensact::hal::iHAL* hal{nullptr};

public:
    sensact::hal::iHAL* CreateHalAndBusmasters(IInitializationContext& ctx, std::vector<AbstractBusmaster*>& outBusmasters) override
    {
        auto* h = new sensact::hal::SensactUpControl::cHAL(ctx.TempHandle);
        this->hal = h;
        CreateBusmastersFromStationConfig(h, 0, {GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC}, outBusmasters, false);
        // static_cast genuegt: FindFirst liefert nur Apps mit GetAppType() == FINGR, das ist ausschliesslich cFingerprint
        auto* fingerprintApp = static_cast<sensact::apps::cFingerprint*>(sensact::apps::cApplications::FindFirst(sensact::eAppType::FINGR));
        if (fingerprintApp == nullptr)
        {
            RTOS_LOG_WARN("No fingerprint app in the station configuration -- fingerprint reader not started");
            ctx.Plugins->push_back(webmanager::JournalPlugin::GetSingleton());
            return h;
        }

        nvs_handle_t nvsFingerName2FingerIndex;
        nvs_handle_t nvsFingerIndex2SchedulerName;
        nvs_handle_t nvsFingerIndex2ActionIndex;
        nvs_handle_t nvsSchedulerName2SchedulerObjHandle;
        ESP_ERROR_CHECK(nvs_open_from_partition(ctx.NvsPartitionName, NVS_FINGER_NAME_2_FINGER_INDEX_NAMESPACE, NVS_READWRITE, &nvsFingerName2FingerIndex));
        ESP_ERROR_CHECK(nvs_open_from_partition(ctx.NvsPartitionName, NVS_FINGER_INDEX_2_SCHEDULER_NAME_NAMESPACE, NVS_READWRITE, &nvsFingerIndex2SchedulerName));
        ESP_ERROR_CHECK(nvs_open_from_partition(ctx.NvsPartitionName, NVS_FINGER_INDEX_2_ACTION_INDEX_NAMESPACE, NVS_READWRITE, &nvsFingerIndex2ActionIndex));
        ESP_ERROR_CHECK(nvs_open_from_partition(ctx.NvsPartitionName, NVS_SCHEDULER_NAMESPACE, NVS_READWRITE, &nvsSchedulerName2SchedulerObjHandle));

        auto* sched = new scheduler::Scheduler(nvsSchedulerName2SchedulerObjHandle);
        sched->Begin();

        auto* fingerprintAdapter = new fingerprint::FingerprintWebmanagerSensactAdapter(h, nvsFingerName2FingerIndex, nvsFingerIndex2SchedulerName, nvsFingerIndex2ActionIndex);
        auto* fpm = new fingerprint::R503ProManager(UART_NUM_1, sensact::hal::SensactUpControl::P::FINGER_IRQ, fingerprintAdapter, sched, nvsFingerName2FingerIndex, nvsFingerIndex2SchedulerName, nvsFingerIndex2ActionIndex);
        fpm->Begin(sensact::hal::SensactUpControl::P::FINGER_TX_HOST, sensact::hal::SensactUpControl::P::FINGER_RX_HOST);
        fingerprintAdapter->Begin(fingerprintApp, fpm, sched);
        ctx.Plugins->push_back(fingerprintAdapter);

        ctx.Plugins->push_back(webmanager::JournalPlugin::GetSingleton());

        return h;
    }

    void CreateHosts(IInitializationContext& ctx, sensact::iHostContext* hostCtx, std::vector<sensact::iHost*>& outHosts) override
    {
        auto* applicationHost = new cApplicationHost(this->hal, hostCtx, ctx.CanMBP, ctx.Usersettings);
        outHosts.push_back(applicationHost);
        ctx.Plugins->push_back(applicationHost);
        StartPvInverter(ctx);
    }

private:
    // Hoymiles-Wechselrichter ueber den nRF24 der Platine (SPI2), wenn die Station eine pvInverter-App hat
    // Voruebergehend aus: die Hoymiles-Abfrage erreicht den HM-1500 an der Seitentuer nicht (keine
    // Antwort, vermutlich Funkreichweite) -- wieder einschalten, sobald das geklaert ist.
    static constexpr bool HOYMILES_ENABLED{false};

    void StartPvInverter(IInitializationContext& ctx)
    {
        using namespace sensact::hal::SensactUpControl;
        if (!HOYMILES_ENABLED)
        {
            RTOS_LOG_INFO("Hoymiles/nRF24 deactivated (HOYMILES_ENABLED=false in board_init.hh)");
            return;
        }
        // static_cast genuegt: nur cPvInverter meldet GetAppType() == PVINV
        auto* pv = static_cast<sensact::apps::cPvInverter*>(sensact::apps::cApplications::FindFirst(sensact::eAppType::PVINV));
        if (pv == nullptr)
        {
            RTOS_LOG_INFO("No pvInverter app in the station configuration -- nRF24/Hoymiles not started");
            return;
        }
        // DTU-Seriennummer (Absender): wie bei OpenDTU frei waehlbar, hier aus der MAC dieser Station
        uint8_t mac[6]{};
        esp_efuse_mac_get_default(mac);
        const uint64_t dtuSerial = 0x199900000000ULL | ((uint64_t)mac[2] << 24) | ((uint64_t)mac[3] << 16) | ((uint64_t)mac[4] << 8) | mac[5];
        constexpr uint8_t CONFIG_CRC16{0b00001100}; // EN_CRC, CRCO (2 Byte CRC) wie OpenDTU
        auto* radio = new Nrf24Receiver(CONFIG_CRC16, P::NRF_CE, P::NRF_IRQ);
        radio->SetupSpi(SPI2_HOST, P::NRF_MISO, P::NRF_MOSI, P::NRF_SCLK, P::NRF_CS);
        auto* web = new hoymiles::WebmanagerPlugin();
        ctx.Plugins->push_back(web);
        auto* manager = new hoymiles::Manager(radio, dtuSerial, pv->serial, pv->pollMs);
        RTOS_LOG_INFO("PV: polling Hoymiles %04lX%08lX every %lu ms (DTU %04lX%08lX)", (unsigned long)(pv->serial >> 32), (unsigned long)(pv->serial & 0xFFFFFFFF),
                      (unsigned long)pv->pollMs, (unsigned long)(dtuSerial >> 32), (unsigned long)(dtuSerial & 0xFFFFFFFF));
        manager->Begin(new HoymilesFanOut(pv, web));
    }
};

}
