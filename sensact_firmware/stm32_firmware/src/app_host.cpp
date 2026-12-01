#include <rtos/log/log.hpp>
#include "app_host.hpp"
#include "station_config.hh"

#include <sensact_commons.hh>

#include "cApplications.hh"


namespace sensact {

#include <common/sendCommandImplementation.inc>
#include <common/publishEventImplementation.inc>

using apps::cApplications;

void cApplicationHost::Setup() {
    localAppIds.clear();
    for (uint16_t appId = 0; appId < cApplications::AppIdCount(); appId++) {
        apps::cApplication* const app = cApplications::Get(appId);
        if (!app) continue;
        localAppIds.push_back(appId);
        const eAppCallResult r = app->Setup(this);
        if ((uint8_t)r < (uint8_t)eAppCallResult::GENERIC_ERROR) {
            RTOS_LOG_INFO("%s configured", AppName(appId));
        } else {
            RTOS_LOG_ERROR("%s: setup failed: %s", AppName(appId), eAppCallResultStr[(int)r]);
        }
    }
    statusBuffer.assign(localAppIds.size(), std::array<uint16_t, 4>{0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF});
    canDual.SetSendNew(config::Station.sendNewCanIds);
    RTOS_LOG_INFO("CAN: receiving old and new CAN-ID scheme, sending %s", canDual.SendsNew() ? "new" : "old");
    appNeedsFastLoop.assign(localAppIds.size(), false);
    RTOS_LOG_INFO("%u local applications", (unsigned)localAppIds.size());
}

void cApplicationHost::Loop() {
    nowForCurrentLoop = io.Now();
    const std::size_t bucket = currentLoopBucket;
    currentLoopBucket = (currentLoopBucket + 1) % LOOP_BUCKET_COUNT;
    for (std::size_t i = 0; i < localAppIds.size(); i++) {
        if ((i % LOOP_BUCKET_COUNT) != bucket && !appNeedsFastLoop[i]) {
            continue;  // "kalte" App: spaetestens in LOOP_BUCKET_COUNT Takten wieder dran
        }
        const u16 appId = localAppIds[i];
        apps::cApplication* const app = cApplications::Get(appId);
        const eAppCallResult r = app->Loop(this);
        appNeedsFastLoop[i] = app->NeedsFastLoop();
        if (r == eAppCallResult::OK) {
            // reihum eine App pro Sekunde (nur im neuen Schema geht das auf den Bus)
            if (canDual.SendsNew() && i == nextRegularStatus && nowForCurrentLoop - lastStatusSent >= 1000) {
                nextRegularStatus = (nextRegularStatus + 1) % localAppIds.size();
                const eFillStatusResult f = app->FillStatus(*this, statusBuffer[i]);
                if ((uint8_t)f < (uint8_t)eFillStatusResult::GENERIC_ERROR && f != eFillStatusResult::NO_STATUS) {
                    PublishStatus((eApplicationID)appId, eApplicationStatus::REGULAR_STATUS, statusBuffer[i]);
                }
            }
            continue;
        }
        const eFillStatusResult f = app->FillStatus(*this, statusBuffer[i]);
        if ((uint8_t)f >= (uint8_t)eFillStatusResult::GENERIC_ERROR || f == eFillStatusResult::NO_STATUS) {
            continue;
        }
        if ((uint8_t)r >= (uint8_t)eAppCallResult::GENERIC_ERROR) {
            RTOS_LOG_WARN("%s: error %s in loop", AppName(appId), eAppCallResultStr[(int)r]);
            PublishStatus((eApplicationID)appId, eApplicationStatus::ERROR_ON_CYCLIC, statusBuffer[i]);
        } else {
            RTOS_LOG_INFO("%s: status=[%u,%u,%u,%u]", AppName(appId), statusBuffer[i][0], statusBuffer[i][1],
                 statusBuffer[i][2], statusBuffer[i][3]);
            PublishStatus((eApplicationID)appId, eApplicationStatus::CHANGED, statusBuffer[i]);
        }
    }
}

void cApplicationHost::OfferMessage(CANMessage& m) {
    eCanMessageType type;
    if (canMBP.ParseCanMessageType(m, type) != ErrorCode::OK) {
        return;
    }
    if (type == eCanMessageType::ApplicationStatus) {
        uint16_t source;
        uint8_t statusType;
        canMBP.ParseApplicationStatusMessageId(m, source, statusType);
        if (m.DataLen < 8 || source >= cApplications::AppIdCount() || cApplications::Get(source) != nullptr) {
            return;
        }
        std::array<uint16_t, 4> st;
        for (std::size_t k = 0; k < 4; k++) st[k] = (uint16_t)(m.Data[2 * k] | (m.Data[2 * k + 1] << 8));
        nowForCurrentLoop = io.Now();
        OfferStatusToLocalApps((eApplicationID)source, st);
        return;
    }
    if (type != eCanMessageType::ApplicationCommand) {
        return;
    }
    uint16_t appId;
    uint8_t command;
    canMBP.ParseApplicationCommandMessageId(m, appId, command);
    if (appId >= cApplications::AppIdCount()) {
        return;  // ein anderes Haus oder eine neuere Konfiguration: nicht fuer uns
    }
    apps::cApplication* const app = cApplications::Get(appId);
    if (app == nullptr) {
        return;  // eine App einer anderen Station - kein Fehler
    }
    nowForCurrentLoop = io.Now();
    RTOS_LOG_INFO("CAN CMD %s cmd=%u", AppName(appId), command);
    (void)OnApplicationCommand(app, (eCommandType)command, canMBP.GetPayloadStart(m), canMBP.GetPayloadLen(m));
}

ErrorCode cApplicationHost::OnApplicationCommand(apps::cApplication* app, eCommandType command,
                                                 const uint8_t* const payload, uint8_t payloadLength) {
    (void)payloadLength;
    iSensactContext* ctx = this;
    switch (command) {
#include <common/parseCommand.inc>
        default:
            return ErrorCode::INVALID_COMMAND;
    }
    return ErrorCode::OK;
}

void cApplicationHost::SendApplicationCommandToMessageBus(eApplicationID destinationApp, eCommandType command,
                                                          uint8_t* payload, uint8_t payloadLength) {
    if (destinationApp == eApplicationID::NO_APPLICATION) {
        return;
    }
    if ((uint16_t)destinationApp >= cApplications::AppIdCount()) {
        RTOS_LOG_ERROR("command to an invalid application id %u", (unsigned)destinationApp);
        return;
    }
    if (apps::cApplication* const app = cApplications::Get(destinationApp)) {
        RTOS_LOG_INFO("CMD %s -> %s (local)", (unsigned)command < sizeof(CommandNames) / sizeof(CommandNames[0]) ? CommandNames[(unsigned)command] : "?",
             AppName(destinationApp));
        (void)OnApplicationCommand(app, command, payload, payloadLength);  // lokal: nicht ueber den Bus
        if (IsOperatorCommand(command)) {
            if (app->GetAppType() == eAppType::PWM) {
                std::array<uint16_t, 4> s{};
                app->FillStatus(*this, s);  // cSinglePWM: [0] an, [3] Zielhelligkeit
                io.CommandFeedback(iHostIo::Feedback::LocalDimmer, s[0] != 0 ? s[3] : 0);
            } else {
                io.CommandFeedback(iHostIo::Feedback::Local, 0);
            }
        }
        return;
    }
    RTOS_LOG_INFO("CMD %s -> %s (CAN)", (unsigned)command < sizeof(CommandNames) / sizeof(CommandNames[0]) ? CommandNames[(unsigned)command] : "?",
         AppName(destinationApp));
    if (IsOperatorCommand(command)) {
        io.CommandFeedback(iHostIo::Feedback::Remote, 0);
    }
    CANMessage m;
    if (canMBP.BuildApplicationCommandMessage((u16)destinationApp, (u8)command, payload, payloadLength, m) == ErrorCode::OK) {
        if (!io.SendCan(m)) {
            RTOS_LOG_ERROR("CAN send queue full, command %u to %s lost", (unsigned)command, AppName(destinationApp));
        }
    }
}

void cApplicationHost::PublishApplicationEventToMessageBus(eApplicationID sourceApp, eEventType event,
                                                           const uint8_t* const payload, uint8_t payloadLength) {
    CANMessage m;
    if (canMBP.BuildApplicationEventMessage((u16)sourceApp, (u8)event, payload, payloadLength, m) == ErrorCode::OK) {
        (void)io.SendCan(m);  // im alten CAN-ID-Schema gibt es keine Events (Build... liefert einen Fehler)
    }
}

void cApplicationHost::OfferStatusToLocalApps(eApplicationID source, const std::array<uint16_t, 4>& status) {
    for (const u16 id : localAppIds) {
        if (id != (u16)source) cApplications::Get(id)->OnStatusOf(source, status, this);
    }
}

void cApplicationHost::PublishStatus(eApplicationID app, eApplicationStatus statusType,
                                     const std::array<uint16_t, 4>& status) {
    OfferStatusToLocalApps(app, status);
    uint8_t bytes[8];
    for (std::size_t i = 0; i < 4; ++i) {
        bytes[2 * i] = (uint8_t)(status[i] & 0xFF);
        bytes[2 * i + 1] = (uint8_t)(status[i] >> 8);
    }
    CANMessage m;
    if (canMBP.BuildApplicationStatusMessage((u16)app, (u8)statusType, bytes, 8, m) == ErrorCode::OK) {
        (void)io.SendCan(m);  // nur mit dem neuen CAN-ID-Schema
        lastStatusSent = nowForCurrentLoop;
    }
}

bool cApplicationHost::GetUnixTime(int64_t& unixSecs) {
    unixSecs = 0;
    return false;  // keine Uhr auf dem F103 (zeitgesteuerte Apps laufen auf ESP32-Stationen)
}

bool cApplicationHost::GetLocalTime(struct tm& localTime) {
    (void)localTime;
    return false;
}

void cApplicationHost::SetRGBLed(uint8_t index, CRGB color) {
    io.SetRgbLed(index, (uint32_t(color.r) << 16) | (uint32_t(color.g) << 8) | color.b);
}

void cApplicationHost::UnColorizeAllRGBLed() { io.ClearRgbLeds(); }

bool cApplicationHost::IsOperatorCommand(eCommandType c) {
    switch (c) {
        case eCommandType::TOGGLE:
        case eCommandType::TOGGLE_SPECIAL:
        case eCommandType::ON:
        case eCommandType::OFF:
        case eCommandType::UP:
        case eCommandType::DOWN:
        case eCommandType::STOP:
        case eCommandType::START:
        case eCommandType::STEP_VERTICAL:
        case eCommandType::SET_VERTICAL_TARGET:
            return true;
        default:
            return false;
    }
}

void cApplicationHost::PlayMP3(uint8_t volume0_255, const uint8_t* buf, size_t len) {
    (void)volume0_255;
    (void)buf;
    (void)len;
    if (!soundWarned) {
        RTOS_LOG_WARN("no sound on this station");
        soundWarned = true;
    }
}

void cApplicationHost::LoadPersistedParams(eApplicationID appId, std::array<uint16_t, 4>& params) {
    (void)appId;
    (void)params;  // nichts gespeichert: die Defaults des Aufrufers bleiben
}

void cApplicationHost::SavePersistedParams(eApplicationID appId, const std::array<uint16_t, 4>& params) {
    (void)params;
    RTOS_LOG_WARN("%s: parameters are not persisted on this station", AppName(appId));
}

}  // namespace sensact
