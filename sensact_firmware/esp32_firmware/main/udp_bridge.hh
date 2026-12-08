#pragma once
// CAN<->UDP-Bruecke (s. docs/konzepte/04-kommunikation.md, Abschnitt "UDP-Bruecke").
//
// Stern: die Blaetter (Stationen mit messageBus="udp", nur WLAN) sprechen nur mit dem Gateway
// (udpGateway="true", am CAN-Bus). UDP-Unicast, ein Port. Jedes Paket ist mit dem Schluessel K_s des
// Blattes signiert (HMAC-SHA256, 16 Byte) und traegt (bootCounter, seq) gegen Wiederholung.
// Protokoll, Regeln und Tests: sensact-middleware/udp_bridge_protocol.hh.
//
// Aufteilung: der Socket laeuft in einer eigenen FreeRTOS-Task; der Nodemaster spricht nur ueber zwei
// Queues mit ihr (Enqueue/TryReceive, beide nicht blockierend) -- das Netz kann den 20-ms-Tick nie
// aufhalten. Im Gateway prueft die Task jeden Frame eines Blattes (Signatur, Replay, Whitelist,
// Ratenbegrenzung), reicht ihn an den Nodemaster (CAN + lokale Hosts) und direkt an die anderen
// Blaetter weiter -- nie zurueck an die Quelle.
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <nvs.h>
#include <lwip/sockets.h>
#include <lwip/netdb.h>
#include <mbedtls/md.h>
#include <psa/crypto.h>
#if __has_include(<mdns.h>)
#include <mdns.h>
#define SENSACT_UDP_BRIDGE_HAS_MDNS 1
#endif
#include <rtos/log/log.hpp>
#include <sensact_commons.hh>
#include <udp_bridge_protocol.hh>
#include "wsprotocol_cpp/ws_protocol.hh"
#include "webmanager_base.hh"
#include "messagecodes.hh"

namespace sensact
{
    namespace ub = sensact::udpbridge;

    enum class eUdpRole : uint8_t
    {
        NONE = 0,
        LEAF = 1,
        GATEWAY = 2,
    };

    struct UdpBridgePeerConfig
    {
        uint16_t station{0};
        uint8_t nodeIndex{0};
        ub::Key key{};
        std::vector<uint16_t> sourceApps;
        std::vector<uint16_t> targetApps;
    };

    struct UdpBridgeConfig
    {
        eUdpRole role{eUdpRole::NONE};
        uint16_t ownStation{0};
        uint16_t port{ub::DEFAULT_PORT};
        std::string gatewayHost;
        uint16_t gatewayStation{0};
        ub::Key leafKey{};
        std::vector<uint16_t> deniedApps;
        std::vector<UdpBridgePeerConfig> peers; // Gateway: die Blaetter
    };

    // Liest den Teil "UDP-Bruecke" der Stationskonfiguration (sensactcfg::StationConfig, Felder Udp*).
    inline bool LoadUdpBridgeConfig(const uint8_t *data, size_t len, uint16_t ownStation, UdpBridgeConfig &out, std::string &error)
    {
        namespace cfg = WsProtocol::sensactcfg;
        out = UdpBridgeConfig{};
        cfg::StationConfig::Payload c{};
        if (!cfg::StationConfig::Decode(data, len, c))
        {
            error = "station configuration cannot be decoded";
            return false;
        }
        out.ownStation = ownStation;
        out.role = (eUdpRole)c.udpRole;
        out.port = c.udpPort ? c.udpPort : ub::DEFAULT_PORT;
        out.gatewayHost = c.udpGatewayHost ? c.udpGatewayHost : "";
        out.gatewayStation = c.udpGatewayStation;
        for (size_t i = 0; i < c.udpDeniedAppsCount; i++)
        {
            uint16_t v{};
            if (cfg::DecodeStationConfigUdpDeniedAppsElementAt(c.udpDeniedAppsData, i, v))
                out.deniedApps.push_back(v);
        }
        if (out.role == eUdpRole::LEAF)
        {
            if (c.udpKeyCount != ub::KEY_LEN || out.gatewayHost.empty())
            {
                error = "UDP leaf without key or gateway host";
                return false;
            }
            for (size_t i = 0; i < ub::KEY_LEN; i++)
                cfg::DecodeStationConfigUdpKeyElementAt(c.udpKeyData, i, out.leafKey[i]);
        }
        bool keyError = false;
        bool ok = cfg::DecodeStationConfigUdpPeersElements(c.udpPeersData, c.udpPeersDataSize, c.udpPeersCount, [&](const auto &p) {
            UdpBridgePeerConfig pc;
            pc.station = p.station;
            pc.nodeIndex = p.nodeIndex;
            if (p.keyCount != ub::KEY_LEN)
            {
                keyError = true;
                return;
            }
            for (size_t i = 0; i < ub::KEY_LEN; i++)
                cfg::DecodeUdpPeerKeyElementAt(p.keyData, i, pc.key[i]);
            for (size_t i = 0; i < p.sourceAppsCount; i++)
            {
                uint16_t v{};
                if (cfg::DecodeUdpPeerSourceAppsElementAt(p.sourceAppsData, i, v))
                    pc.sourceApps.push_back(v);
            }
            for (size_t i = 0; i < p.targetAppsCount; i++)
            {
                uint16_t v{};
                if (cfg::DecodeUdpPeerTargetAppsElementAt(p.targetAppsData, i, v))
                    pc.targetApps.push_back(v);
            }
            out.peers.push_back(std::move(pc));
        });
        if (!ok || keyError)
        {
            error = "UDP peer list cannot be decoded";
            return false;
        }
        if (out.role == eUdpRole::GATEWAY && out.peers.empty())
        {
            error = "UDP gateway without peers";
            return false;
        }
        return true;
    }

    class cUdpBridge
    {
    public:
        static constexpr size_t QUEUE_DEPTH{64};
        static constexpr int64_t KEEPALIVE_MS{1000};
        static constexpr int64_t PEER_TIMEOUT_MS{10000};
        static constexpr int64_t RESOLVE_RETRY_MS{5000};
        static constexpr uint32_t RATE_PER_SECOND{50};
        static constexpr uint32_t RATE_BURST{20};

        explicit cUdpBridge(UdpBridgeConfig &&c) : cfg(std::move(c))
        {
            txQueue = xQueueCreate(QUEUE_DEPTH, sizeof(ub::Frame));
            rxQueue = xQueueCreate(QUEUE_DEPTH, sizeof(ub::Frame));
            assert(txQueue && rxQueue);
            if (cfg.role == eUdpRole::LEAF)
            {
                Peer gw;
                gw.station = cfg.gatewayStation;
                gw.key = cfg.leafKey;
                peers.push_back(std::move(gw));
            }
            else
            {
                for (auto &pc : cfg.peers)
                {
                    Peer p;
                    p.station = pc.station;
                    p.key = pc.key;
                    p.policyCfg = &pc;
                    peers.push_back(std::move(p));
                }
            }
        }

        bool IsLeaf() const { return cfg.role == eUdpRole::LEAF; }
        bool IsGateway() const { return cfg.role == eUdpRole::GATEWAY; }

        // Startet die Socket-Task (nach dem Start des Webmanagers, s. main.cc).
        void Start()
        {
            bootCounter = NextBootCounter();
            SelectHmac();
            RTOS_LOG_INFO("UDP bridge: %s, station %u, port %u, boot counter %lu, %u peer(s)%s%s", IsLeaf() ? "LEAF" : "GATEWAY",
                          cfg.ownStation, cfg.port, (unsigned long)bootCounter, (unsigned)peers.size(),
                          IsLeaf() ? ", gateway " : "", IsLeaf() ? cfg.gatewayHost.c_str() : "");
            xTaskCreate([](void *p) { ((cUdpBridge *)p)->Task(); }, "UdpBridge", 4096 * 2, this, 5, nullptr);
        }

        // Nodemaster -> Bruecke. Nicht blockierend; volle Queue = Frame verworfen (gezaehlt).
        bool Enqueue(const CANMessage &m)
        {
            ub::Frame f{};
            f.id = m.Id & ub::CAN_ID_MASK;
            f.len = (uint8_t)std::min<size_t>(m.DataLen, 8);
            std::memcpy(f.data, m.Data, f.len);
            if (xQueueSend(txQueue, &f, 0) != pdTRUE)
            {
                dropQueue++;
                return false;
            }
            return true;
        }

        // Bruecke -> Nodemaster: bereits gepruefte Frames. Nicht blockierend.
        bool TryReceive(CANMessage &m)
        {
            ub::Frame f{};
            if (xQueueReceive(rxQueue, &f, 0) != pdTRUE)
                return false;
            m.Id = f.id;
            m.DataLen = f.len;
            std::memcpy(m.Data, f.data, 8);
            return true;
        }

        // Eine Zeile fuer GetStatusMessage des Nodemasters
        int StatusLine(char *buf, size_t len)
        {
            int64_t now = NowMs();
            unsigned up = 0;
            for (auto &p : peers)
                if (p.up)
                    up++;
            int n;
            if (IsLeaf())
            {
                auto &g = peers[0];
                n = snprintf(buf, len, "UDP leaf: gateway %s%s, last rx %lds ago, tx %lu rx %lu; drops auth %lu replay %lu filter %lu queue %lu\n",
                             cfg.gatewayHost.c_str(), g.up ? " up" : " DOWN", g.lastRxMs < 0 ? -1L : (long)((now - g.lastRxMs) / 1000),
                             (unsigned long)g.txFrames, (unsigned long)g.rxFrames, (unsigned long)dropAuth, (unsigned long)dropReplay,
                             (unsigned long)dropWhitelist, (unsigned long)dropQueue);
            }
            else
            {
                n = snprintf(buf, len, "UDP gateway: %u/%u leaves up; drops auth %lu replay %lu filter %lu rate %lu queue %lu\n", up, (unsigned)peers.size(),
                             (unsigned long)dropAuth, (unsigned long)dropReplay, (unsigned long)dropWhitelist, (unsigned long)dropRate, (unsigned long)dropQueue);
            }
            if (n < 0)
                return 0;
            return (size_t)n >= len ? (int)(len ? len - 1 : 0) : n;
        }

    private:
        struct Peer
        {
            uint16_t station{0};
            ub::Key key{};
            const UdpBridgePeerConfig *policyCfg{nullptr};
            ub::ReplayGuard replay;
            ub::TokenBucket bucket{RATE_PER_SECOND, RATE_BURST};
            bool haveAddr{false};
            sockaddr_in addr{};
            int64_t lastRxMs{-1};
            int64_t lastTxMs{-1};
            int64_t lastResolveMs{INT64_MIN / 2};
            bool up{false};
            uint32_t rxFrames{0};
            uint32_t txFrames{0};
            std::vector<ub::Frame> pending;
        };

        UdpBridgeConfig cfg;
        std::vector<Peer> peers;
        QueueHandle_t txQueue{nullptr};
        QueueHandle_t rxQueue{nullptr};
        int sock{-1};
        uint32_t bootCounter{0};
        uint32_t seq{0};
        ub::HmacFn hmac{ub::HmacSha256Portable};
        bool wasNetworkUp{false};
        std::atomic<uint32_t> dropAuth{0}, dropReplay{0}, dropWhitelist{0}, dropRate{0}, dropQueue{0};
        uint32_t journaled[5]{};
        int64_t lastJournalMs{INT64_MIN / 2};
        int64_t lastLogMs{0};

        static int64_t NowMs() { return esp_timer_get_time() / 1000; }

        static void HmacMbedtls(const uint8_t *key, size_t keyLen, const uint8_t *msg, size_t msgLen, uint8_t out[32])
        {
            if (mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, keyLen, msg, msgLen, out) != 0)
                ub::HmacSha256Portable(key, keyLen, msg, msgLen, out);
        }

        // mbedtls (Hardware-SHA) nur, wenn es mit der getesteten portablen Implementierung uebereinstimmt
        void SelectHmac()
        {
            psa_crypto_init();
            const uint8_t key[4] = {'J', 'e', 'f', 'e'};
            const char *msg = "what do ya want for nothing?";
            uint8_t a[32], b[32];
            ub::HmacSha256Portable(key, 4, (const uint8_t *)msg, strlen(msg), a);
            if (mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, 4, (const uint8_t *)msg, strlen(msg), b) == 0 && memcmp(a, b, 32) == 0)
            {
                hmac = HmacMbedtls;
            }
            else
            {
                RTOS_LOG_WARN("UDP bridge: mbedtls HMAC self test failed, using portable implementation");
                hmac = ub::HmacSha256Portable;
            }
        }

        static uint32_t NextBootCounter()
        {
            nvs_handle_t h;
            uint32_t v = 0;
            if (nvs_open("udpbridge", NVS_READWRITE, &h) != ESP_OK)
            {
                RTOS_LOG_ERROR("UDP bridge: NVS not available, boot counter starts at time-based value");
                return (uint32_t)(esp_timer_get_time() & 0x7FFFFFFF) | 1;
            }
            nvs_get_u32(h, "boot", &v);
            v++;
            if (nvs_set_u32(h, "boot", v) != ESP_OK || nvs_commit(h) != ESP_OK)
                RTOS_LOG_ERROR("UDP bridge: boot counter could not be stored");
            nvs_close(h);
            return v;
        }

        void Journal(messagecodes::C code, uint32_t data);

        bool OpenSocket()
        {
            sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (sock < 0)
                return false;
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_port = htons(cfg.port);
            a.sin_addr.s_addr = htonl(INADDR_ANY);
            if (bind(sock, (sockaddr *)&a, sizeof a) != 0)
            {
                RTOS_LOG_ERROR("UDP bridge: bind to port %u failed (errno %d)", cfg.port, errno);
                close(sock);
                sock = -1;
                return false;
            }
            RTOS_LOG_INFO("UDP bridge: listening on UDP port %u", cfg.port);
            return true;
        }

        bool Resolve(Peer &p)
        {
            addrinfo hints{};
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_DGRAM;
            addrinfo *res = nullptr;
            std::string names[2] = {cfg.gatewayHost, cfg.gatewayHost + ".local"};
            for (auto &name : names)
            {
                if (getaddrinfo(name.c_str(), nullptr, &hints, &res) == 0 && res)
                {
                    p.addr = *(sockaddr_in *)res->ai_addr;
                    p.addr.sin_port = htons(cfg.port);
                    freeaddrinfo(res);
                    p.haveAddr = true;
                    RTOS_LOG_INFO("UDP bridge: gateway %s resolved to %s", name.c_str(), inet_ntoa(p.addr.sin_addr));
                    return true;
                }
                if (res)
                    freeaddrinfo(res);
                res = nullptr;
            }
#ifdef SENSACT_UDP_BRIDGE_HAS_MDNS
            esp_ip4_addr_t ip{};
            if (mdns_query_a(cfg.gatewayHost.c_str(), 1500, &ip) == ESP_OK)
            {
                p.addr = {};
                p.addr.sin_family = AF_INET;
                p.addr.sin_port = htons(cfg.port);
                p.addr.sin_addr.s_addr = ip.addr;
                p.haveAddr = true;
                RTOS_LOG_INFO("UDP bridge: gateway %s resolved via mDNS to %s", cfg.gatewayHost.c_str(), inet_ntoa(p.addr.sin_addr));
                return true;
            }
#endif
            RTOS_LOG_WARN("UDP bridge: gateway %s cannot be resolved", cfg.gatewayHost.c_str());
            return false;
        }

        void SendTo(Peer &p, const ub::Frame *frames, size_t n, int64_t now)
        {
            if (sock < 0 || !p.haveAddr)
                return;
            uint8_t buf[ub::MAX_PACKET_LEN];
            ub::Header h{cfg.ownStation, p.station, bootCounter, ++seq, (uint8_t)n};
            size_t len = ub::Encode(h, frames, n, p.key, buf, sizeof buf, hmac);
            if (len == 0)
                return;
            if (sendto(sock, buf, len, 0, (sockaddr *)&p.addr, sizeof p.addr) < 0)
            {
                RTOS_LOG_DEBUG("UDP bridge: sendto station %u failed (errno %d)", p.station, errno);
                return;
            }
            p.lastTxMs = now;
            p.txFrames += n;
        }

        void FlushPending(int64_t now)
        {
            for (auto &p : peers)
            {
                size_t pos = 0;
                while (pos < p.pending.size())
                {
                    size_t n = std::min(ub::MAX_FRAMES, p.pending.size() - pos);
                    SendTo(p, p.pending.data() + pos, n, now);
                    pos += n;
                }
                p.pending.clear();
            }
        }

        // Frames vom Nodemaster (CAN-Empfang des Gateways, eigene Nachrichten der Station)
        void DrainTx()
        {
            ub::Frame f{};
            while (xQueueReceive(txQueue, &f, 0) == pdTRUE)
            {
                if (IsLeaf())
                {
                    if (peers[0].haveAddr)
                        peers[0].pending.push_back(f);
                    continue;
                }
                if (!ub::AllowedToLeaf(f.id, cfg.deniedApps.data(), cfg.deniedApps.size()))
                    continue;
                for (auto &p : peers)
                    if (p.haveAddr && p.up)
                        p.pending.push_back(f);
            }
        }

        void HandlePacket(const uint8_t *buf, size_t len, const sockaddr_in &from, int64_t now)
        {
            ub::Header h{};
            if (ub::PeekHeader(buf, len, h) != ub::DecodeResult::OK || h.dst != cfg.ownStation)
            {
                dropAuth++;
                return;
            }
            size_t idx = 0;
            while (idx < peers.size() && peers[idx].station != h.src)
                idx++;
            if (idx == peers.size())
            {
                dropAuth++;
                return;
            }
            Peer &p = peers[idx];
            static ub::Frame frames[ub::MAX_FRAMES];
            ub::DecodeResult r = ub::DecodeVerified(buf, len, p.key, h, frames, hmac);
            if (r != ub::DecodeResult::OK)
            {
                dropAuth++;
                RTOS_LOG_DEBUG("UDP bridge: packet from %s claiming station %u dropped: %s", inet_ntoa(from.sin_addr), h.src, ub::ToString(r));
                return;
            }
            if (!p.replay.Accept(h.bootCounter, h.seq))
            {
                dropReplay++;
                return;
            }
            // Adresse aus dem authentisierten Paket (DHCP-Wechsel, Gateway lernt so die Blaetter)
            if (!p.haveAddr || p.addr.sin_addr.s_addr != from.sin_addr.s_addr || p.addr.sin_port != from.sin_port)
            {
                p.addr = from;
                p.haveAddr = true;
                RTOS_LOG_INFO("UDP bridge: station %u at %s:%u", p.station, inet_ntoa(from.sin_addr), ntohs(from.sin_port));
            }
            p.lastRxMs = now;
            if (!p.up)
            {
                p.up = true;
                RTOS_LOG_INFO("UDP bridge: station %u up (boot %lu)", p.station, (unsigned long)h.bootCounter);
                Journal(messagecodes::C::UDP_BRIDGE_PEER_UP, p.station);
            }
            for (size_t i = 0; i < h.frameCount; i++)
            {
                const ub::Frame &f = frames[i];
                if (IsGateway())
                {
                    const auto *pc = p.policyCfg;
                    ub::LeafPolicy pol{pc->nodeIndex, pc->sourceApps.data(), pc->sourceApps.size(), pc->targetApps.data(), pc->targetApps.size()};
                    if (!ub::AllowedFromLeaf(f.id, pol, cfg.deniedApps.data(), cfg.deniedApps.size()))
                    {
                        dropWhitelist++;
                        RTOS_LOG_WARN("UDP bridge: frame 0x%08lX from station %u not allowed", (unsigned long)f.id, p.station);
                        continue;
                    }
                    if (!p.bucket.TryTake(now))
                    {
                        dropRate++;
                        continue;
                    }
                    p.rxFrames++;
                    if (xQueueSend(rxQueue, &f, 0) != pdTRUE)
                        dropQueue++;
                    // an die anderen Blaetter, nie zurueck an die Quelle
                    if (ub::AllowedToLeaf(f.id, cfg.deniedApps.data(), cfg.deniedApps.size()))
                    {
                        for (size_t j = 0; j < peers.size(); j++)
                            if (j != idx && peers[j].haveAddr && peers[j].up)
                                peers[j].pending.push_back(f);
                    }
                }
                else
                {
                    if (!ub::AllowedToLeaf(f.id, cfg.deniedApps.data(), cfg.deniedApps.size()))
                    {
                        dropWhitelist++;
                        continue;
                    }
                    p.rxFrames++;
                    if (xQueueSend(rxQueue, &f, 0) != pdTRUE)
                        dropQueue++;
                }
            }
        }

        void ReceiveAll(int64_t now)
        {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(sock, &rfds);
            timeval tv{0, 10 * 1000};
            if (select(sock + 1, &rfds, nullptr, nullptr, &tv) <= 0)
                return;
            uint8_t buf[ub::MAX_PACKET_LEN + 1];
            for (int i = 0; i < 16; i++)
            {
                sockaddr_in from{};
                socklen_t fromLen = sizeof from;
                int n = recvfrom(sock, buf, sizeof buf, MSG_DONTWAIT, (sockaddr *)&from, &fromLen);
                if (n <= 0)
                    break;
                HandlePacket(buf, (size_t)n, from, now);
            }
        }

        void Housekeeping(int64_t now)
        {
            for (auto &p : peers)
            {
                if (p.up && now - p.lastRxMs > PEER_TIMEOUT_MS)
                {
                    p.up = false;
                    RTOS_LOG_WARN("UDP bridge: station %u silent for %lld ms", p.station, (long long)(now - p.lastRxMs));
                    Journal(messagecodes::C::UDP_BRIDGE_PEER_LOST, p.station);
                }
                if (IsLeaf() && (!p.haveAddr || !p.up) && now - p.lastResolveMs > RESOLVE_RETRY_MS)
                {
                    p.lastResolveMs = now;
                    Resolve(p);
                }
                // Lebenszeichen: das Blatt immer (damit das Gateway seine Adresse kennt), das Gateway an erreichbare Blaetter
                if (p.haveAddr && (IsLeaf() || p.up) && now - p.lastTxMs >= KEEPALIVE_MS)
                    SendTo(p, nullptr, 0, now);
            }
            uint32_t counts[5] = {dropAuth, dropReplay, dropWhitelist, dropRate, dropQueue};
            static constexpr messagecodes::C codes[5] = {messagecodes::C::UDP_BRIDGE_AUTH_FAIL, messagecodes::C::UDP_BRIDGE_REPLAY, messagecodes::C::UDP_BRIDGE_WHITELIST,
                                                         messagecodes::C::UDP_BRIDGE_RATE_LIMIT, messagecodes::C::UDP_BRIDGE_QUEUE_FULL};
            if (now - lastJournalMs > 10000)
            {
                for (int i = 0; i < 5; i++)
                {
                    if (counts[i] != journaled[i])
                    {
                        RTOS_LOG_WARN("UDP bridge: %s (total %lu)", messagecodes::N[(int)codes[i]], (unsigned long)counts[i]);
                        Journal(codes[i], counts[i]);
                        journaled[i] = counts[i];
                        lastJournalMs = now;
                    }
                }
            }
            if (now - lastLogMs > 60000)
            {
                lastLogMs = now;
                for (auto &p : peers)
                    RTOS_LOG_INFO("UDP bridge: station %u %s, addr %s, last rx %lld ms ago, tx %lu rx %lu frames", p.station, p.up ? "up" : "down",
                                  p.haveAddr ? inet_ntoa(p.addr.sin_addr) : "-", p.lastRxMs < 0 ? -1LL : (long long)(now - p.lastRxMs),
                                  (unsigned long)p.txFrames, (unsigned long)p.rxFrames);
            }
        }

        void Task()
        {
            while (true)
            {
                int64_t now = NowMs();
                auto *wm = webmanager::aWebmanagerBase::GetActiveInstance();
                bool netUp = wm && wm->IsNetworkUp();
                if (!netUp)
                {
                    wasNetworkUp = false;
                    // ohne Netz nichts aufstauen: Kommandos von vor Minuten sollen nicht spaeter wirken
                    ub::Frame f{};
                    while (xQueueReceive(txQueue, &f, 0) == pdTRUE)
                    {
                    }
                    for (auto &p : peers)
                        if (p.up)
                        {
                            p.up = false;
                            Journal(messagecodes::C::UDP_BRIDGE_PEER_LOST, p.station);
                        }
                    vTaskDelay(pdMS_TO_TICKS(100));
                    continue;
                }
                if (!wasNetworkUp)
                {
                    wasNetworkUp = true;
                    if (IsLeaf())
                    {
                        // Latenz: kein WLAN-Stromsparen auf Blaettern (sonst bis zu einige 100 ms Verzoegerung)
                        esp_err_t e = esp_wifi_set_ps(WIFI_PS_NONE);
                        RTOS_LOG_INFO("UDP bridge: Wi-Fi power save off (%s)", esp_err_to_name(e));
                        peers[0].lastResolveMs = INT64_MIN / 2; // sofort neu aufloesen
                    }
                }
                if (sock < 0 && !OpenSocket())
                {
                    vTaskDelay(pdMS_TO_TICKS(1000));
                    continue;
                }
                ReceiveAll(now);
                now = NowMs();
                DrainTx();
                FlushPending(now);
                Housekeeping(now);
            }
        }
    };

    // Journal aus logger.hh (nur in main.cc definiert, dort wird diese Datei eingebunden)
    inline void cUdpBridge::Journal(messagecodes::C code, uint32_t data)
    {
        LOGGER::Journal(code, data);
    }
}
