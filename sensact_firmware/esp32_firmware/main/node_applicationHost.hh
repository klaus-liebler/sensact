#pragma once

#include <vector>
#include "can_message_builder_parser.hh"
#include "iSensactContext.hh"
#include "interfaces.hh"
#include "hal.hh"
#include <cApplication.hh>
#include <webmanager_interfaces.hh>
#include <webmanager_plugins/usersettings_plugin.hh>
#include "wsprotocol_cpp/ws_protocol.hh"
namespace sensact
{
    class cApplicationHost : public iHost, public sensact::apps::iSensactContext, public webmanager::iWebmanagerPlugin
    {
    private:
        u16 nextStatusApp{0};
        size_t nextStatusAppListIndex{SIZE_MAX};
        std::vector<u16> localAppIds;
        // Bucket-Rotation (s. Loop()): jede App in localAppIds gehoert per (Index % LOOP_BUCKET_COUNT)
        // zu genau einem Bucket, pro Tick ist nur ein Bucket "dran" -- plus alle Apps, die beim
        // letzten Aufruf NeedsFastLoop()==true zurueckgegeben haben (z.B. eine PWM-App waehrend
        // eines Fades), die laufen jeden Tick. So bleibt die Worst-Case-Taktung "kalter" Apps exakt
        // wie zuvor (LOOP_BUCKET_COUNT * NodemasterTask-Periode), waehrend aktiv veraendernde Apps
        // jeden Tick drankommen.
        static constexpr size_t LOOP_BUCKET_COUNT = 5;
        uint16_t currentLoopBucket{0};
        std::vector<bool> appNeedsFastLoop;
        u16 appCnt{0};
        size_t statusBufferLength{0};
        tms_t lastSentMessageOnMessageBus{0};
        tms_t nowForCurrentLoop{0};
        sensact::hal::iHAL *hal;
        iHostContext *hostCtx;
        aCANMessageBuilderParser *canMBP;
        UsersettingsPlugin *usersettingsPlugin;

        QueueHandle_t webCommandQueue{nullptr};
        webmanager::iWebmanagerCallback *webmanager_callback{nullptr};
        std::vector<std::array<uint16_t, 4>> statusBuffer; // je App-Nummer des Hauses, Groesse aus der Stationskonfiguration (Setup)

        void FindNextStatusApp();
        ErrorCode PublishApplicationStatus(eApplicationID sourceApp, eApplicationStatus statusType, std::array<uint16_t,4> &payload);
        void OfferStatusToLocalApps(eApplicationID sourceApp, const std::array<uint16_t, 4> &status);
        void SendApplicationCommandToMessageBus(eApplicationID destinationApp, eCommandType command, uint8_t *payload, uint8_t payloadLength);
        void PublishApplicationEventToMessageBus(eApplicationID sourceApp, eEventType event, const uint8_t *const payload, uint8_t payloadLength);
        ErrorCode OnApplicationCommand(sensact::apps::cApplication *app, eCommandType command, const uint8_t *const payload, uint8_t payloadLength);

		webmanager::eMessageReceiverResult handleRequestCommand(WsProtocol::Responder& reply, const WsProtocol::sensact::RequestCommand::Payload& req);


		webmanager::eMessageReceiverResult handleRequestStatus(WsProtocol::Responder& reply, const WsProtocol::sensact::RequestStatus::Payload& req);
    public:
        cApplicationHost(sensact::hal::iHAL *hal, iHostContext *hostCtx, aCANMessageBuilderParser *canMBP, UsersettingsPlugin *usersettingsPlugin);
        ErrorCode Setup(iHostContext &ctx) override;
        ErrorCode Loop(iHostContext &ctx) override;
        ErrorCode OfferMessage(iHostContext &ctx, CANMessage &m) override;
        int GetStatusMessage(iHostContext& ctx, char* buffer, size_t remainingLen) override;
        tms_t Now() override;
        bool GetUnixTime(int64_t &unixSecs) override;
        bool GetLocalTime(struct tm &localTime) override;
        void SetU16Output(InOutId id, u16 value) override;
        void GetU16Input(InOutId id, u16 &value) override;
        void SetRGBLed(uint8_t index, CRGB color) override;
        void UnColorizeAllRGBLed() override;
        void GetRotaryEncoderValue(eRotaryEncoder re, uint16_t &value, bool &isPressed) override;
        void PlayMP3(uint8_t volume0_255, const uint8_t *buf, size_t len) override;
        void IsPlayingMP3(bool &isPlaying) override;
        void StopSound() override;
        void LoadPersistedParams(eApplicationID appId, std::array<uint16_t, 4> &params) override;
        void SavePersistedParams(eApplicationID appId, const std::array<uint16_t, 4> &params) override;
        void OnBegin(webmanager::iWebmanagerCallback *callback) override;
        void OnWifiConnect(webmanager::iWebmanagerCallback *callback) override;
        void OnWifiDisconnect(webmanager::iWebmanagerCallback *callback) override;
        void OnTimeUpdate(webmanager::iWebmanagerCallback *callback)override;
        webmanager::eMessageReceiverResult ProvideWebsocketMessage(webmanager::iWebmanagerCallback *callback, WsProtocol::Responder &reply, const uint8_t *frame, size_t frameLen) override;
        #include <common/sendCommandDeclarationsOverride.inc>
        #include <common/publishEventDeclarationsOverride.inc>
    };
}