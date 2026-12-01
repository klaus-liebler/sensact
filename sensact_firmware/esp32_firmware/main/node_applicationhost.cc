
#include <rtos/log/log.hpp>
#include <sensact_commons.hh>
#include <sensact_projectconfig.hh>
#include "node_applicationHost.hh"
#include "cApplications.hh"
#include "cApplication.hh"
#include "iSensactContext.hh"

namespace sensact
{

#include <common/sendCommandImplementation.inc>
#include <common/publishEventImplementation.inc>

void cApplicationHost::OnBegin(webmanager::iWebmanagerCallback *callback){
    this->webmanager_callback=callback;
}
void cApplicationHost::OnWifiConnect(webmanager::iWebmanagerCallback *callback){
    this->webmanager_callback=callback;
}
void cApplicationHost::OnWifiDisconnect(webmanager::iWebmanagerCallback *callback){
    this->webmanager_callback=callback;
}
void cApplicationHost::OnTimeUpdate(webmanager::iWebmanagerCallback *callback){
    this->webmanager_callback=callback;
}

webmanager::eMessageReceiverResult cApplicationHost::handleRequestCommand(WsProtocol::Responder& reply, const WsProtocol::sensact::RequestCommand::Payload& req){
    const uint16_t reqId = (uint16_t)req.id;
    const char* reqName = reqId < sensact::apps::cApplications::AppIdCount() ? sensact::AppName(reqId) : "INVALID_APP_ID";
    RTOS_LOG_INFO("WEB CMD target=%s(%u) cmd=%u payloadLen=%u", reqName, reqId, (uint16_t)req.cmd, (uint16_t)req.payload.len);
    CommandMessage message{
        (sensact::eApplicationID)reqId,
        (sensact::eCommandType)req.cmd,
        {req.payload.data[0],req.payload.data[1],req.payload.data[2],req.payload.data[3],req.payload.data[4],req.payload.data[5],req.payload.data[6],req.payload.data[7]},
        (uint8_t)req.payload.len
    };
    xQueueSend(this->webCommandQueue, (void *)&message, pdMS_TO_TICKS(100));
    reply.Send(WsProtocol::sensact::ResponseCommand::Encode, WsProtocol::sensact::ResponseCommand::Payload{});
    return webmanager::eMessageReceiverResult::OK;
}

webmanager::eMessageReceiverResult cApplicationHost::handleRequestStatus(WsProtocol::Responder& reply, const WsProtocol::sensact::RequestStatus::Payload& req){
    // hoechstens so viele Eintraege, wie ResponseStatus aufnehmen kann ([BinaryMaxItemCount(128)] in sensact.cs)
    static constexpr size_t MAX_STATES = 128;
    static uint8_t states_scratch[MAX_STATES * WsProtocol::sensact::ResponseStatusStates_ELEMENT_SIZE];
    size_t count = 0;
    for(size_t i=0;i<req.idsCount && count < MAX_STATES; i++){
        WsProtocol::sensact::ApplicationIdValue idVal{};
        if (!WsProtocol::sensact::DecodeRequestStatusIdsElementAt(req.idsData, i, idVal)) continue;
        uint16_t id = (uint16_t)idVal.value;
        if (id >= this->statusBuffer.size()) continue;
        auto &state = this->statusBuffer[id];
        WsProtocol::sensact::ResponseStatusItem item{};
        item.id = idVal.value;
        for (size_t k=0;k<4;k++) item.status.data[k] = state[k];
        size_t off = count * WsProtocol::sensact::ResponseStatusStates_ELEMENT_SIZE;
        size_t written = WsProtocol::sensact::EncodeResponseStatusStatesElement(item, states_scratch + off, sizeof(states_scratch) - off);
        if (written == 0) break;
        count++;
    }

    WsProtocol::sensact::ResponseStatus::Payload resp{};
    resp.statesData = states_scratch;
    resp.statesCount = count;

    reply.Send(WsProtocol::sensact::ResponseStatus::Encode, resp);
    return webmanager::eMessageReceiverResult::OK;
}

webmanager::eMessageReceiverResult cApplicationHost::ProvideWebsocketMessage(webmanager::iWebmanagerCallback *callback, WsProtocol::Responder &reply, const uint8_t *frame, size_t frameLen){
    namespace sa = WsProtocol::sensact;
    this->webmanager_callback=callback;
    if (reply.Request().namespaceId != sa::NAMESPACE_ID)
        return webmanager::eMessageReceiverResult::NOT_FOR_ME;

    switch (reply.Request().messageTypeId)
    {
    case sa::RequestCommand::TYPE_ID:
        return webmanager::Handle(reply, frame, frameLen, sa::RequestCommand::Decode,
                                  [this](WsProtocol::Responder& r, const sa::RequestCommand::Payload& q) { return handleRequestCommand(r, q); });
    case sa::RequestStatus::TYPE_ID:
        return webmanager::Handle(reply, frame, frameLen, sa::RequestStatus::Decode,
                                  [this](WsProtocol::Responder& r, const sa::RequestStatus::Payload& q) { return handleRequestStatus(r, q); });
    default:
        return webmanager::eMessageReceiverResult::NOT_FOR_ME;  // the requester gets UnknownMessage
    }
}

ErrorCode cApplicationHost::OnApplicationCommand(sensact::apps::cApplication *app, eCommandType command, const uint8_t *const payload, uint8_t payloadLength)
    {
        iSensactContext *ctx = this;
        switch (command)
        {
#include <common/parseCommand.inc>
        default:
            return ErrorCode::INVALID_COMMAND;
        }
        return ErrorCode::OK;
    }

    void cApplicationHost::FindNextStatusApp()
    {
        if (localAppIds.empty())
        {
            return;
        }
        nextStatusAppListIndex = (nextStatusAppListIndex + 1) % localAppIds.size();
        nextStatusApp = localAppIds[nextStatusAppListIndex];
    }

    ErrorCode cApplicationHost::PublishApplicationStatus(eApplicationID sourceApp, eApplicationStatus statusType, std::array<uint16_t,4> &payload)
    {
        uint8_t byteArray[8];
        for (size_t i = 0; i < payload.size(); ++i) {
            byteArray[2 * i] = static_cast<uint8_t>(payload[i] & 0xFF); // Niedrigwertiges Byte
            byteArray[2 * i + 1] = static_cast<uint8_t>((payload[i] >> 8) & 0xFF); // Hochwertiges Byte
        }
        
        if(this->webmanager_callback!=nullptr){
            WsProtocol::sensact::NotifyStatus::Payload notify{};
            notify.id = (uint16_t)sourceApp;
            for (size_t k=0;k<4;k++) notify.status.data[k] = payload[k];
            uint8_t buf[32];
            size_t len = WsProtocol::sensact::NotifyStatus::Encode(notify, buf, sizeof(buf));
            if (len > 0) (void)webmanager_callback->SendRawAsync(buf, len);
        }
        OfferStatusToLocalApps(sourceApp, payload);
        CANMessage m;
        if(canMBP->BuildApplicationStatusMessage((u16)sourceApp, (u8)statusType, byteArray, 8, m)==ErrorCode::OK){
            hostCtx->PublishOnMessageBus(m, true);
        }
        this->lastSentMessageOnMessageBus =  hal->GetMillisS64();
        return ErrorCode::OK;
    }

    // Status einer App an die lokalen Apps, die andere beobachten (cApplication::OnStatusOf)
    void cApplicationHost::OfferStatusToLocalApps(eApplicationID sourceApp, const std::array<uint16_t, 4> &status)
    {
        for (u16 id : this->localAppIds)
        {
            if (id == (u16)sourceApp) continue;
            sensact::apps::cApplications::Get(id)->OnStatusOf(sourceApp, status, this);
        }
    }

    void cApplicationHost::SendApplicationCommandToMessageBus(eApplicationID destinationApp, eCommandType commmandType, uint8_t *payload, uint8_t payloadLength)
    {
        if (destinationApp == eApplicationID::NO_APPLICATION)
        {
            return;
        }
        if ((uint16_t)destinationApp >= sensact::apps::cApplications::AppIdCount())
        {
            RTOS_LOG_ERROR("Trying to send to an invalid application id %i", (uint16_t)destinationApp);
            return;
        }

        sensact::apps::cApplication *const app = sensact::apps::cApplications::Get(destinationApp);
        RTOS_LOG_INFO("CMD DISPATCH target=%s(%u) cmd=%u local=%s payloadLen=%u", sensact::AppName((uint16_t)destinationApp), (uint16_t)destinationApp, (uint16_t)commmandType, app != nullptr ? "true" : "false", payloadLength);
        if (app != nullptr)
        {
            // only in this case, the message can be processed local; no need to send it to the CAN bus
            this->OnApplicationCommand(app, commmandType, payload, payloadLength);
            return;
        }
        CANMessage m;
        if(canMBP->BuildApplicationCommandMessage((u16)destinationApp, (u8)commmandType, payload, payloadLength, m)==ErrorCode::OK){
            hostCtx->PublishOnMessageBus(m, true);
        }   
        this->lastSentMessageOnMessageBus =  hal->GetMillisS64();
    }

    void cApplicationHost::PublishApplicationEventToMessageBus(eApplicationID sourceApp, eEventType event, const uint8_t *const payload, uint8_t payloadLength)
    {
        if (sourceApp == eApplicationID::NO_APPLICATION)
        {
            return;
        }
        if ((uint16_t)sourceApp >= sensact::apps::cApplications::AppIdCount())
        {
            RTOS_LOG_ERROR("Trying to send to an invalid application id %i", (uint16_t)sourceApp);
            return;
        }
        CANMessage m;
        if(canMBP->BuildApplicationEventMessage((u16)sourceApp, (u8)event, payload, payloadLength,  m)==ErrorCode::OK){
            hostCtx->PublishOnMessageBus(m, false);
        }
        this->lastSentMessageOnMessageBus =  hal->GetMillisS64();
    }

    cApplicationHost::cApplicationHost(sensact::hal::iHAL *hal, iHostContext *hostCtx, aCANMessageBuilderParser *canMBP, UsersettingsPlugin *usersettingsPlugin) : hal(hal), hostCtx(hostCtx), canMBP(canMBP), usersettingsPlugin(usersettingsPlugin)
    {
        this->webCommandQueue = xQueueCreate(3, sizeof(CommandMessage));
    }
    
    void cApplicationHost::PlayMP3(uint8_t volume0_255, const uint8_t *buf, size_t len)
    {
        ErrorCode err = hal->PlayMP3(volume0_255, buf, len);
        if (err != ErrorCode::OK)
        {
            RTOS_LOG_ERROR("PlayMP3 raised error %s", ErrorCodeStr[(int)err]);
        }
    }

    void cApplicationHost::IsPlayingMP3(bool &isPlaying){
        ErrorCode err = hal->IsPlayingMP3(isPlaying);
        if (err != ErrorCode::OK)
        {
            RTOS_LOG_ERROR("IsPlayingMP3 raised error %s", ErrorCodeStr[(int)err]);
        }
    }

    void cApplicationHost::StopSound()
    {
        ErrorCode err = hal->StopSound();
        if (err != ErrorCode::OK)
        {
            RTOS_LOG_ERROR("StopSound raised error %s", ErrorCodeStr[(int)err]);
        }
    }

    void cApplicationHost::LoadPersistedParams(eApplicationID appId, std::array<uint16_t, 4> &params)
    {
        if (!usersettingsPlugin)
        {
            return;
        }
        for (size_t slot = 0; slot < params.size(); slot++)
        {
            char key[16];
            snprintf(key, sizeof(key), "a%u_p%u", (unsigned)appId, (unsigned)slot);
            int32_t value{0};
            // Absichtlich kein Log bei ESP_ERR_NVS_NOT_FOUND -- das ist der Normalfall vor dem
            // allerersten "Speichern"-Klick und params[slot] behaelt dann einfach seinen (vom
            // Aufrufer vorgegebenen) Default-Wert.
            if (usersettingsPlugin->GetIntegerSetting({"appparams", key}, &value) == ESP_OK)
            {
                params[slot] = (uint16_t)value;
            }
        }
    }

    void cApplicationHost::SavePersistedParams(eApplicationID appId, const std::array<uint16_t, 4> &params)
    {
        if (!usersettingsPlugin)
        {
            return;
        }
        for (size_t slot = 0; slot < params.size(); slot++)
        {
            char key[16];
            snprintf(key, sizeof(key), "a%u_p%u", (unsigned)appId, (unsigned)slot);
            esp_err_t err = usersettingsPlugin->SetIntegerSetting({"appparams", key}, (int32_t)params[slot]);
            if (err != ESP_OK)
            {
                RTOS_LOG_ERROR("SavePersistedParams: SetIntegerSetting(%s) raised error %s", key, esp_err_to_name(err));
            }
        }
    }


    tms_t cApplicationHost::Now()
    {
        return nowForCurrentLoop;
    }

    // Vor dem ersten SNTP-Abgleich steht die Uhr irgendwo bei 1970 -- alles vor 2024 gilt als
    // "nicht gestellt". Die Zeitzone setzt der Webmanager (TZ, s. webmanager_base.hh).
    static constexpr time_t CLOCK_VALID_AFTER = 1704067200; // 2024-01-01T00:00:00Z

    bool cApplicationHost::GetUnixTime(int64_t &unixSecs)
    {
        time_t now = ::time(nullptr); // ::, sonst Namespace sensact::time
        unixSecs = (int64_t)now;
        return now >= CLOCK_VALID_AFTER;
    }

    bool cApplicationHost::GetLocalTime(struct tm &localTime)
    {
        time_t now = ::time(nullptr); // ::, sonst Namespace sensact::time
        return now >= CLOCK_VALID_AFTER && localtime_r(&now, &localTime) != nullptr;
    }

    void cApplicationHost::SetRGBLed(uint8_t index, CRGB color)
    {
        ErrorCode err = hal->StageRGBLed(index, color);
        if (err != ErrorCode::OK)
        {
            RTOS_LOG_ERROR("SetRGBLed raised error %s", ErrorCodeStr[(int)err]);
        }
    }
    
    void cApplicationHost::UnColorizeAllRGBLed()
    {
        ErrorCode err = hal->StageUnColorizeAllRGBLed();
        if (err != ErrorCode::OK)
        {
            RTOS_LOG_ERROR("UnColorizeAllRGBLed raised error %s", ErrorCodeStr[(int)err]);
        }
    }

    void cApplicationHost::SetU16Output(InOutId id, u16 value)
    {
        ErrorCode err = this->hostCtx->SetU16Output(id, value);
        if (err != ErrorCode::OK)
        {
            RTOS_LOG_ERROR("SetU16Output {'id':%d}  raised error %s",(int)id, ErrorCodeStr[(int)err]);
        }
    }

    void cApplicationHost::GetU16Input(InOutId id, u16 &value)
    {
        ErrorCode err = this->hostCtx->GetU16Input(id, value);
        if (err != ErrorCode::OK)
        {
            RTOS_LOG_ERROR("GetU16Input raised error %02X", (int)err);
        }
    }
    
    void cApplicationHost::GetRotaryEncoderValue(eRotaryEncoder re, uint16_t &value, bool &isPressed)
    {
        ErrorCode err = hal->GetRotaryEncoderValue(re, value, isPressed);
        if (err != ErrorCode::OK)
        {
            RTOS_LOG_ERROR("GetRotaryEncoderValue raised error %02X", (int)err);
        }
    }

    ErrorCode cApplicationHost::Setup(iHostContext &ctx)
    {
        // Groesse aus der Stationskonfiguration (cApplications); ohne Konfiguration keine Apps (Sicherheitsmodus)
        this->statusBuffer.assign(sensact::apps::cApplications::AppIdCount(), std::array<uint16_t, 4>{});
        for (uint16_t appId = 0; appId < sensact::apps::cApplications::AppIdCount(); appId++)
        {
            this->statusBuffer[appId].fill(0xFFFF); //for all apps, even for the nonlocal.  fill with 0xFFFF, so that we can see, if the app has provided a status or not
            sensact::apps::cApplication *const app = sensact::apps::cApplications::Get(appId);
            if (!app) continue;
            this->localAppIds.push_back(appId);
            sensact::eAppCallResult appResult = app->Setup(this);
            if ((uint8_t)appResult < (uint8_t)eAppCallResult::GENERIC_ERROR)
            {
                RTOS_LOG_INFO("%s App successfully configured", sensact::AppName(appId));
            }
            else
            {
                RTOS_LOG_ERROR("%s Error while configure app: %s", sensact::AppName(appId), eAppCallResultStr[(int)appResult]);
            }
            //Too many messages! statusBuffer = new uint8_t[8]; // only for one single Application
            //statusBuffer[0] = (uint8_t)appResult;
            //PublishApplicationStatus((eApplicationID)appId, eApplicationStatus::STARTED, statusBuffer, 8);
            //delete[] statusBuffer;
            appCnt++;
        }
        this->appNeedsFastLoop.assign(this->localAppIds.size(), false);
        FindNextStatusApp();
        RTOS_LOG_INFO("%u local applications have been configured.", appCnt);
        return ErrorCode::OK;
    }

    ErrorCode cApplicationHost::OfferMessage(iHostContext &ctx, CANMessage &m)
    {
        uint16_t appId;
        uint8_t commandType;
        uint8_t eventId;
        sensact::apps::cApplication *app;
        eCanMessageType type;
        ErrorCode err = canMBP->ParseCanMessageType(m, type);
        if (err != ErrorCode::OK)
        {
            char dataHex[3 * sizeof(m.Data) + 1];
            for (size_t i = 0; i < m.DataLen && i < sizeof(m.Data); i++)
            {
                sprintf(&dataHex[3 * i], "%02X ", m.Data[i]);
            }
            dataHex[3 * (m.DataLen < sizeof(m.Data) ? m.DataLen : sizeof(m.Data))] = '\0';
            RTOS_LOG_ERROR("canMBP->ParseCanMessageType(m, type) raised error %s; m.Id=0x%08" PRIX32 " (type-mask-byte=0x%02X) m.DataLen=%u m.Data=[%s]",
                 ErrorCodeStr[(int)err], m.Id, (unsigned)((m.Id & MessageTypeMask) >> 24), (unsigned)m.DataLen, dataHex);
            return err;
        }

        switch (type)
        {
        case eCanMessageType::ApplicationCommand:
            if (sensact::config::TRACE_COMMANDS)
                canMBP->TraceCommandMessage(m);
            canMBP->ParseApplicationCommandMessageId(m, appId, commandType);
            if (appId >= sensact::apps::cApplications::AppIdCount())
            {
                RTOS_LOG_ERROR("Received ApplicationCommand. Unknown target applicationID %i", appId);
                return ErrorCode::INVALID_APPLICATION_ID;
            }
            RTOS_LOG_INFO("CAN CMD target=%s(%u) cmd=%u", sensact::AppName(appId), appId, commandType);
            app = sensact::apps::cApplications::Get(appId);
            if (app != nullptr)
            {
                this->OnApplicationCommand(app, (eCommandType)commandType, canMBP->GetPayloadStart(m), canMBP->GetPayloadLen(m));
                // Es ist natürlich kein Fehler, wenn hier an der Node eine Nachricht ankommt, für die lokal keine App hinterlegt ist - eine andere Node wird die schon empfangen...
            }
            return ErrorCode::OK;
        case eCanMessageType::ApplicationEvent:
            if (sensact::config::TRACE_EVENTS)
                canMBP->TraceEventMessage(m);
            canMBP->ParseApplicationEventMessageId(m, appId, eventId);
            if (appId >= sensact::apps::cApplications::AppIdCount())
            {
                RTOS_LOG_ERROR("Received ApplicationEvent. Unknown source applicationID %i", appId);
                return ErrorCode::INVALID_APPLICATION_ID;
            }
            app = nullptr; // Events werden (noch) nicht ausgewertet, s. known-issues T7
            if (app != nullptr)
            {
                RTOS_LOG_ERROR("Received ApplicationEvent, but this is not yet implemented");
                return ErrorCode::NOT_YET_IMPLEMENTED;
                //app->OnEvent((eApplicationID)appId, (eEventType)commandOrEventId, rcvMessage.Data, rcvMessage.Length);
            }
            return ErrorCode::OK;
        case eCanMessageType::ApplicationStatus:
        {
            // Status einer App einer anderen Station (nur im neuen CAN-ID-Schema): merken, damit die
            // Weboberflaeche den Zustand ALLER Apps zeigt, und an beobachtende lokale Apps weitergeben.
            uint8_t statusType;
            canMBP->ParseApplicationStatusMessageId(m, appId, statusType);
            if (appId >= this->statusBuffer.size() || m.DataLen < 8)
                return ErrorCode::OK_BUT_NOT_NEEDED;
            if (sensact::apps::cApplications::Get(appId) != nullptr)
                return ErrorCode::OK; // eine lokale App: deren Status kennen wir selbst
            auto &st = this->statusBuffer[appId];
            for (size_t k = 0; k < 4; k++)
                st[k] = (uint16_t)(m.Data[2 * k] | (m.Data[2 * k + 1] << 8));
            if (this->webmanager_callback != nullptr && statusType != (uint8_t)eApplicationStatus::REGULAR_STATUS)
            {
                WsProtocol::sensact::NotifyStatus::Payload notify{};
                notify.id = appId;
                for (size_t k = 0; k < 4; k++) notify.status.data[k] = st[k];
                uint8_t buf[32];
                size_t len = WsProtocol::sensact::NotifyStatus::Encode(notify, buf, sizeof(buf));
                if (len > 0) (void)webmanager_callback->SendRawAsync(buf, len);
            }
            OfferStatusToLocalApps((eApplicationID)appId, st);
            return ErrorCode::OK;
        }
        default:
            return ErrorCode::OK_BUT_NOT_NEEDED;
        }
    }

    ErrorCode cApplicationHost::Loop(iHostContext &ctx)
    {
        CommandMessage message;
        this->nowForCurrentLoop = ctx.Now();
        while (xQueueReceive(this->webCommandQueue, (void *)&message, 0)==pdTRUE)
        {
            this->SendApplicationCommandToMessageBus(message.target, message.command, message.payload, message.payloadLength);
        }
        uint16_t bucket = this->currentLoopBucket;
        this->currentLoopBucket = (uint16_t)((this->currentLoopBucket + 1) % LOOP_BUCKET_COUNT);
        for (size_t i = 0; i < this->localAppIds.size(); i++)
        {
            bool inBucketThisTick = (i % LOOP_BUCKET_COUNT) == bucket;
            if (!inBucketThisTick && !this->appNeedsFastLoop[i])
            {
                // "Kalte" App, dieses Mal nicht dran -- kommt spaetestens in LOOP_BUCKET_COUNT
                // Ticks wieder an die Reihe (gleiche Worst-Case-Taktung wie vor der Bucket-Rotation).
                continue;
            }
            u16 appId = this->localAppIds[i];
            sensact::apps::cApplication *const app = sensact::apps::cApplications::Get(appId);
            eAppCallResult appResult = app->Loop(this);
            this->appNeedsFastLoop[i] = app->NeedsFastLoop();
            if ((uint8_t)appResult >=(uint8_t)eAppCallResult::GENERIC_ERROR)
            {
                RTOS_LOG_WARN("%s: Error %s happened during loop ->Publish!", sensact::AppName(appId), eAppCallResultStr[(int)appResult]);
                auto fillStatusResult=app->FillStatus(*this, this->statusBuffer[appId]);
                if((uint8_t)fillStatusResult>=(uint8_t)eFillStatusResult::GENERIC_ERROR){
                    RTOS_LOG_WARN("%s: Raised FillStatusResult %s", sensact::AppName(appId), eFillStatusResultStr[(int)fillStatusResult]);
                }else if(fillStatusResult!=eFillStatusResult::NO_STATUS){
                    PublishApplicationStatus((eApplicationID)appId, eApplicationStatus::ERROR_ON_CYCLIC, this->statusBuffer[appId]);
                }
                continue;
            }
            else if (appResult != eAppCallResult::OK)
            {
                // Something interesting happened. Report everybody!
                auto fillStatusResult=app->FillStatus(*this, this->statusBuffer[appId]);
                if((uint8_t)fillStatusResult>=(uint8_t)eFillStatusResult::GENERIC_ERROR){
                    RTOS_LOG_WARN("%s raised FillStatusResult %s while publishing because of %s.", sensact::AppName(appId), eFillStatusResultStr[(int)fillStatusResult], eAppCallResultStr[(int)appResult]);
                }else if(fillStatusResult!=eFillStatusResult::NO_STATUS){
                    RTOS_LOG_INFO("%s: Something insteresting happened, namely (%s) -> Publish!", sensact::AppName(appId), eAppCallResultStr[(int)appResult]);
                    RTOS_LOG_INFO("%s: status=[%u,%u,%u,%u]", sensact::AppName(appId), (uint32_t)this->statusBuffer[appId][0], (uint32_t)this->statusBuffer[appId][1], (uint32_t)this->statusBuffer[appId][2], (uint32_t)this->statusBuffer[appId][3]);
                    PublishApplicationStatus((eApplicationID)appId, eApplicationStatus::CHANGED, this->statusBuffer[appId]);
                }
                
            }
            else if (nowForCurrentLoop - lastSentMessageOnMessageBus > 1000 && appId == nextStatusApp)
            {
                //This app is the one that is asked for pulish the next regular status
                auto fillStatusResult=app->FillStatus(*this, this->statusBuffer[appId]);
                if((uint8_t)fillStatusResult>=(uint8_t)eFillStatusResult::GENERIC_ERROR){
                    RTOS_LOG_WARN("%s raised FillStatusResult %s while pulishing regular status.", sensact::AppName(appId), eFillStatusResultStr[(int)fillStatusResult]);
                }else if(fillStatusResult!=eFillStatusResult::NO_STATUS){
                    RTOS_LOG_DEBUG("%s is asked to publish the next regular status with success", sensact::AppName(appId));
                    PublishApplicationStatus((eApplicationID)appId, eApplicationStatus::REGULAR_STATUS, this->statusBuffer[appId]);
                }
                FindNextStatusApp();
            }
        }
        return ErrorCode::OK;
    }

    int cApplicationHost::GetStatusMessage(iHostContext& ctx, char* buffer, size_t remainingLen){
        return snprintf(buffer, remainingLen, "\tApplicationHost ok!\n");
    }

/*
    ErrorCode cApplicationHost::PostEventFiltered(const MODEL::eApplicationID sourceApp, const MODEL::eEventType evt, std::vector<eEventType> localEvts, std::vector<eEventType> busEvts, uint8_t *payload, uint8_t payloadLength)
    {
        for (auto &test : localEvents)
        {
            if (evt == test)
            {
                cApplication *app = MODEL::Glo2locEvt[(uint16_t)sourceApp];
                if (app != NULL)
                {
                    app->OnEvent(sourceApp, evt, payload, payloadLength);
                }
                break;
            }
        }
        for (auto &test : busEvents)
        {
            if (evt == test)
            {
                PostEvent(sourceApp, evt, payload, payloadLength);
                break;
            }
        }
    }
    */

}