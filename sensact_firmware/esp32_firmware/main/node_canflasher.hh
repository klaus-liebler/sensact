#pragma once
// ESP32-Station als Gateway: flasht die Firmware einer CAN-Bus-Station (sensactUp/STM32F103,
// sensactHS08/STM32F407) ueber den CAN-Bus. Das Paket (build/<preset>/sensact_f103.bin bzw.
// sensact_f407.bin aus stm32_firmware: Basis-Firmware und
// Stationskonfiguration in einem) laedt die Web-UI ueber POST /files/spiffs/<name> ins LittleFS;
// RequestFlash (ws-Namespace canflash, best_binary_buffers_schema/canflash.cs) nennt die Datei.
//
// Der Ablauf selbst ist der hardwarefreie Sende-Automat stm32_firmware/boot/boot_sender.hpp
// (Host-Tests dort, gleiches Verhalten wie tools/sensact_f103_flash.py): OfferMessage() reicht ihm die
// Antworten des Bootloaders (NodeCommandAcknowledge, 0x03), Loop() ruft poll() im Nodemaster-Takt
// (20 ms). Gesendet wird direkt ueber die HAL, ohne lokale Verteilung an die anderen Hosts.
//
// Threads: ProvideWebsocketMessage() laeuft im Task des Webservers - liest und prueft dort die Datei
// und uebergibt sie unter `mtx` an Loop() (NodemasterTask), das den Automaten allein bedient. Der
// Zustand fuer die Web-UI ist eine Kopie (Snapshot), ebenfalls unter `mtx`.
#include <rtos/log/log.hpp>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <sys/stat.h>

#include <esp_heap_caps.h>

#include <hal.hh>
#include "interfaces.hh"
#include "webmanager_interfaces.hh"
#include "wsprotocol_cpp/ws_protocol.hh"
#include "boot_sender.hpp"

namespace sensact
{
    class cCanFlasherHost : public iHost, public webmanager::iWebmanagerPlugin
    {
    private:
        static constexpr const char *FILES_PREFIX{"/spiffs/"};
        // so lange darf der TX-Puffer voll sein (oder der Knoten keinen CAN-Bus haben), bevor abgebrochen wird
        static constexpr tms_t SEND_BLOCKED_LIMIT_MS{3000};
        static constexpr tms_t NOTIFY_INTERVAL_MS{300};

        struct Snapshot
        {
            boot::SendState state{boot::SendState::Idle};
            uint8_t station{0};
            char packageName[32]{};
            uint8_t packageStation{0};
            uint32_t size{0}, done{0}, crc{0};
            bool upToDate{false};
            char error[112]{};
            bool Busy() const { return state != boot::SendState::Idle && state != boot::SendState::Done && state != boot::SendState::Failed; }
        };

        sensact::hal::iHAL *const hal;
        boot::Sender sender{&cCanFlasherHost::SendFrame, this};
        webmanager::iWebmanagerCallback *callback{nullptr};

        std::mutex mtx; // schuetzt alles bis snapshot
        uint8_t *pendingImage{nullptr};
        uint32_t pendingSize{0};
        int pendingStation{-1};
        bool pendingForce{false};
        bool cancelRequested{false};
        Snapshot snapshot;

        // nur NodemasterTask
        uint8_t *activeImage{nullptr};
        tms_t sendBlockedSince{-1};
        bool cancelledBlocked{false};
        tms_t lastNotify{0};
        boot::SendState notifiedState{boot::SendState::Idle};
        uint32_t notifiedDone{0};
        tms_t now{0};

        static bool SendFrame(void *ctx, const boot::Frame &f)
        {
            auto *self = static_cast<cCanFlasherHost *>(ctx);
            CANMessage m{};
            m.Id = f.id;
            m.DataLen = f.length;
            memcpy(m.Data, f.data.data(), f.length);
            if (self->hal->TrySendCanMessage(m) == ErrorCode::OK)
            {
                self->sendBlockedSince = -1;
                return true;
            }
            if (self->sendBlockedSince < 0)
                self->sendBlockedSince = self->now;
            return false;
        }

        static void FreeImage(uint8_t *&image)
        {
            if (image)
                heap_caps_free(image);
            image = nullptr;
        }

        // Paket aus dem LittleFS lesen und pruefen; Fehler: Text in `why`, Ergebnis nullptr.
        static uint8_t *LoadPackage(const char *path, uint32_t &size, boot::AppHeader &header, boot::SenderText &why)
        {
            why.clear();
            if (strncmp(path, FILES_PREFIX, strlen(FILES_PREFIX)) != 0 || strstr(path, "..") != nullptr)
            {
                why.add("Datei muss im LittleFS liegen (").add(FILES_PREFIX).add("...)");
                return nullptr;
            }
            struct stat st{};
            if (stat(path, &st) != 0)
            {
                why.add("Datei ").add(path).add(" fehlt");
                return nullptr;
            }
            // die Grenze des Boards prueft danach Sender::check (Kopf); hier nur die groesste
            constexpr uint32_t max_size = boot::layout_sensacths08.app_max_size();
            if (st.st_size <= 0 || (uint32_t)st.st_size > max_size)
            {
                why.add("Datei hat ").num((uint32_t)st.st_size).add(" Byte, hoechstens ").num(max_size);
                return nullptr;
            }
            size = (uint32_t)st.st_size;
            // ein Paket ist bis 112 KB (F103) bzw. 496 KB (F407) gross: wenn vorhanden ins PSRAM
            auto *image = (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!image)
                image = (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_8BIT);
            if (!image)
            {
                why.add("kein Speicher fuer ").num(size).add(" Byte");
                return nullptr;
            }
            FILE *fd = fopen(path, "rb");
            const bool read = fd && fread(image, 1, size, fd) == size;
            if (fd)
                fclose(fd);
            if (!read)
            {
                heap_caps_free(image);
                why.add("Datei ").add(path).add(" nicht lesbar");
                return nullptr;
            }
            if (!boot::Sender::check(image, size, header, why))
            {
                heap_caps_free(image);
                return nullptr;
            }
            return image;
        }

        // Aufrufer haelt mtx
        void UpdateSnapshot()
        {
            snapshot.state = sender.state();
            snapshot.station = sender.node();
            strlcpy(snapshot.packageName, sender.header().name, sizeof(snapshot.packageName));
            snapshot.packageStation = (uint8_t)sender.header().node;
            snapshot.size = sender.size();
            snapshot.done = sender.bytes_done();
            snapshot.crc = sender.header().image_crc;
            snapshot.upToDate = sender.up_to_date();
            strlcpy(snapshot.error, sender.error(), sizeof(snapshot.error));
        }

        template <class Payload>
        static void Fill(const Snapshot &s, Payload &p)
        {
            p.state = (WsProtocol::canflash::FlashState)s.state;
            p.station = s.station;
            p.packageName = s.packageName;
            p.packageStation = s.packageStation;
            p.size = s.size;
            p.done = s.done;
            p.crc = s.crc;
            p.upToDate = s.upToDate;
            p.error = s.error;
        }

        void Notify(const Snapshot &s)
        {
            if (!callback)
                return;
            WsProtocol::canflash::NotifyStatus::Payload p{};
            Fill(s, p);
            uint8_t buf[WsProtocol::canflash::NotifyStatus::NotifyStatus_MAX_SIZE];
            size_t len = WsProtocol::canflash::NotifyStatus::Encode(p, buf, sizeof(buf));
            if (len > 0)
                (void)callback->SendRawAsync(buf, len);
        }

        webmanager::eMessageReceiverResult SendStatus(WsProtocol::Responder &reply)
        {
            WsProtocol::canflash::ResponseStatus::Payload resp{};
            Snapshot s;
            {
                std::lock_guard<std::mutex> lock(mtx);
                s = snapshot;
            }
            Fill(s, resp);
            reply.Send(WsProtocol::canflash::ResponseStatus::Encode, resp);
            return webmanager::eMessageReceiverResult::OK;
        }

        webmanager::eMessageReceiverResult HandleFlash(WsProtocol::Responder &reply, const WsProtocol::canflash::RequestFlash::Payload &req)
        {
            WsProtocol::canflash::ResponseFlash::Payload resp{};
            boot::SenderText why;
            {
                std::lock_guard<std::mutex> lock(mtx);
                if (pendingImage || snapshot.Busy())
                    why.add("es laeuft schon eine Uebertragung");
            }
            if (why.empty())
            {
                uint32_t size{0};
                boot::AppHeader header{};
                uint8_t *image = LoadPackage(req.path, size, header, why);
                if (image)
                {
                    std::lock_guard<std::mutex> lock(mtx);
                    if (pendingImage || snapshot.Busy())
                    {
                        heap_caps_free(image);
                        why.add("es laeuft schon eine Uebertragung");
                    }
                    else
                    {
                        pendingImage = image;
                        pendingSize = size;
                        pendingStation = req.useStation ? req.station : -1;
                        pendingForce = req.force;
                        cancelRequested = false;
                        why.add(header.name).add(" (Station ").num(header.node).add(", ").num(size).add(" Byte, CRC32 ")
                            .hex8(header.image_crc).add(") an Station ").num(req.useStation ? req.station : header.node);
                        resp.accepted = true;
                    }
                }
            }
            RTOS_LOG_INFO("RequestFlash %s: %s %s", req.path, resp.accepted ? "accepted" : "refused", why.c_str());
            resp.message = why.c_str();
            reply.Send(WsProtocol::canflash::ResponseFlash::Encode, resp);
            return webmanager::eMessageReceiverResult::OK;
        }

    public:
        explicit cCanFlasherHost(sensact::hal::iHAL *hal) : hal(hal) {}

        ErrorCode Setup(iHostContext &ctx) override
        {
            now = ctx.Now();
            return ErrorCode::OK;
        }

        ErrorCode Loop(iHostContext &ctx) override
        {
            now = ctx.Now();
            const uint32_t t = (uint32_t)now;
            Snapshot s;
            bool force_notify = false;
            {
                std::lock_guard<std::mutex> lock(mtx);
                if (cancelRequested)
                {
                    cancelRequested = false;
                    sender.cancel();
                }
                if (pendingImage)
                {
                    FreeImage(activeImage);
                    activeImage = pendingImage;
                    pendingImage = nullptr;
                    sendBlockedSince = -1;
                    cancelledBlocked = false;
                    if (sender.start(activeImage, pendingSize, pendingStation, pendingForce, t))
                        RTOS_LOG_INFO("flashing %s to station %u", sender.header().name, sender.node());
                    force_notify = true;
                }
                if (sender.busy())
                {
                    sender.poll(t);
                    if (sender.busy() && sendBlockedSince >= 0 && now - sendBlockedSince > SEND_BLOCKED_LIMIT_MS)
                    {
                        sender.cancel(); // Text unten ersetzt
                        cancelledBlocked = true;
                    }
                }
                UpdateSnapshot();
                if (cancelledBlocked)
                    strlcpy(snapshot.error, "CAN: Senden nicht moeglich (kein CAN-Bus oder Bus gestoert)", sizeof(snapshot.error));
                s = snapshot;
            }
            if (!sender.busy() && activeImage)
            {
                FreeImage(activeImage);
                if (s.state == boot::SendState::Done)
                    RTOS_LOG_INFO("station %u runs %s%s", s.station, s.packageName, s.upToDate ? " (was up to date)" : "");
                else
                    RTOS_LOG_WARN("flashing failed: %s", s.error);
            }
            if (force_notify || s.state != notifiedState ||
                (s.done != notifiedDone && now - lastNotify >= NOTIFY_INTERVAL_MS))
            {
                notifiedState = s.state;
                notifiedDone = s.done;
                lastNotify = now;
                Notify(s);
            }
            return ErrorCode::OK;
        }

        ErrorCode OfferMessage(iHostContext &ctx, CANMessage &m) override
        {
            if (!sender.busy() || (m.Id & boot::can_type_mask) != boot::can_reply)
                return ErrorCode::OK;
            boot::Frame f{};
            f.id = m.Id;
            f.length = (uint8_t)(m.DataLen > 8 ? 8 : m.DataLen);
            memcpy(f.data.data(), m.Data, f.length);
            now = ctx.Now();
            sender.on_frame(f, (uint32_t)now); // sendet das naechste Fenster gleich hier
            return ErrorCode::OK;
        }

        int GetStatusMessage(iHostContext &ctx, char *buffer, size_t remainingLen) override
        {
            boot::SendState state;
            {
                std::lock_guard<std::mutex> lock(mtx);
                state = snapshot.state;
            }
            return snprintf(buffer, remainingLen, "\tCanFlasherHost %s\n", boot::state_name(state));
        }

        void OnBegin(webmanager::iWebmanagerCallback *cb) override { callback = cb; }
        void OnWifiConnect(webmanager::iWebmanagerCallback *cb) override {}
        void OnWifiDisconnect(webmanager::iWebmanagerCallback *cb) override {}
        void OnTimeUpdate(webmanager::iWebmanagerCallback *cb) override {}

        webmanager::eMessageReceiverResult ProvideWebsocketMessage(webmanager::iWebmanagerCallback *cb, WsProtocol::Responder &reply, const uint8_t *frame, size_t frameLen) override
        {
            namespace F = WsProtocol::canflash;
            if (reply.Request().namespaceId != F::NAMESPACE_ID)
                return webmanager::eMessageReceiverResult::NOT_FOR_ME;
            switch (reply.Request().messageTypeId)
            {
            case F::RequestFlash::TYPE_ID:
                return webmanager::Handle<F::RequestFlash::Payload>(reply, frame, frameLen, F::RequestFlash::Decode,
                    [this](WsProtocol::Responder &r, const F::RequestFlash::Payload &req) { return HandleFlash(r, req); });
            case F::RequestCancel::TYPE_ID:
            {
                std::lock_guard<std::mutex> lock(mtx);
                cancelRequested = true;
            }
                return SendStatus(reply);
            case F::RequestStatus::TYPE_ID:
                return SendStatus(reply);
            default:
                return webmanager::eMessageReceiverResult::NOT_FOR_ME;
            }
        }
    };
}
