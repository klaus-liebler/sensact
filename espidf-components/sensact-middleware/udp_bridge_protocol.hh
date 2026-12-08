#pragma once
// CAN<->UDP-Bruecke (s. docs/konzepte/04-kommunikation.md, Abschnitt "UDP-Bruecke"): Protokoll ohne
// ESP-IDF-Abhaengigkeit, damit es auf dem PC getestet werden kann
// (sensact-applicationmodel/host_test/tests/test_udp_bridge.cc).
//
// Enthaelt:
//  - SHA-256/HMAC-SHA256 (portabel; auf dem ESP32 nimmt die Firmware mbedtls und prueft beim Start
//    gegen diese Implementierung, s. udp_bridge.hh)
//  - Ableitung des Stationsschluessels K_s = HMAC-SHA256(Hausschluessel, "sensact-udp" || Station u16 LE)
//    (identisch im Builder, modellib/ModelGeneration/Xml/UdpBridgePlan.cs)
//  - Kodieren/Dekodieren/Pruefen eines Pakets
//  - Replay-Schutz (bootCounter, seq) je Gegenstelle
//  - Einordnung eines rohen CAN-Frames (beide CAN-ID-Schemata) und die Weiterleitungsregeln
//  - Token-Bucket fuer die Ratenbegrenzung
//
// Paketformat (alle Zahlen little endian):
//   0  'S' 'B'          Magic
//   2  u8  Version (1)
//   3  u8  Flags (0)
//   4  u16 Quellstation (Stationsnummer = Nummer der Node-App)
//   6  u16 Zielstation
//   8  u32 bootCounter des Absenders (NVS, bei jedem Start +1)
//  12  u32 seq des Absenders (je Start ab 1, je Paket +1)
//  16  u8  Anzahl Frames (0 = nur Lebenszeichen)
//  17  Frames: u32 CAN-Id, u8 Laenge (0..8), Daten[Laenge]
//  ..  16 Byte HMAC-SHA256 (gekuerzt) ueber alles davor, Schluessel K_s des Blattes
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <array>
#include <algorithm>

namespace sensact::udpbridge
{
    constexpr uint16_t DEFAULT_PORT{47110};
    constexpr uint8_t MAGIC0{'S'};
    constexpr uint8_t MAGIC1{'B'};
    constexpr uint8_t VERSION{1};
    constexpr size_t KEY_LEN{32};
    constexpr size_t MAC_LEN{16};
    constexpr size_t HEADER_LEN{17};
    constexpr size_t MAX_FRAMES{32};
    constexpr size_t MAX_FRAME_WIRE_LEN{4 + 1 + 8};
    constexpr size_t MAX_PACKET_LEN{HEADER_LEN + MAX_FRAMES * MAX_FRAME_WIRE_LEN + MAC_LEN};
    constexpr uint32_t CAN_ID_MASK{0x1FFFFFFFU};

    using Key = std::array<uint8_t, KEY_LEN>;

    struct Frame
    {
        uint32_t id;
        uint8_t len;
        uint8_t data[8];
    };

    struct Header
    {
        uint16_t src;
        uint16_t dst;
        uint32_t bootCounter;
        uint32_t seq;
        uint8_t frameCount;
    };

    // ------------------------------------------------------------------------------ SHA-256 / HMAC

    class Sha256
    {
    public:
        Sha256() { Reset(); }
        void Reset()
        {
            static constexpr uint32_t init[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
            std::memcpy(h, init, sizeof h);
            totalLen = 0;
            bufLen = 0;
        }
        void Update(const uint8_t *data, size_t len)
        {
            totalLen += len;
            while (len > 0)
            {
                size_t n = std::min(len, (size_t)64 - bufLen);
                std::memcpy(buf + bufLen, data, n);
                bufLen += n;
                data += n;
                len -= n;
                if (bufLen == 64)
                {
                    Block(buf);
                    bufLen = 0;
                }
            }
        }
        void Final(uint8_t out[32])
        {
            uint64_t bits = totalLen * 8;
            uint8_t pad = 0x80;
            Update(&pad, 1);
            uint8_t zero = 0;
            while (bufLen != 56)
                Update(&zero, 1);
            uint8_t len8[8];
            for (int i = 0; i < 8; i++)
                len8[i] = (uint8_t)(bits >> (56 - 8 * i));
            Update(len8, 8);
            for (int i = 0; i < 8; i++)
            {
                out[4 * i] = (uint8_t)(h[i] >> 24);
                out[4 * i + 1] = (uint8_t)(h[i] >> 16);
                out[4 * i + 2] = (uint8_t)(h[i] >> 8);
                out[4 * i + 3] = (uint8_t)h[i];
            }
        }

    private:
        uint32_t h[8];
        uint64_t totalLen;
        uint8_t buf[64];
        size_t bufLen;
        static uint32_t Rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
        void Block(const uint8_t *p)
        {
            static constexpr uint32_t k[64] = {
                0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
                0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
                0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
                0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
                0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
                0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
                0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
                0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
            uint32_t w[64];
            for (int i = 0; i < 16; i++)
                w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
            for (int i = 16; i < 64; i++)
            {
                uint32_t s0 = Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
                uint32_t s1 = Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
                w[i] = w[i - 16] + s0 + w[i - 7] + s1;
            }
            uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
            for (int i = 0; i < 64; i++)
            {
                uint32_t S1 = Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25);
                uint32_t ch = (e & f) ^ (~e & g);
                uint32_t t1 = hh + S1 + ch + k[i] + w[i];
                uint32_t S0 = Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22);
                uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
                uint32_t t2 = S0 + mj;
                hh = g;
                g = f;
                f = e;
                e = d + t1;
                d = c;
                c = b;
                b = a;
                a = t1 + t2;
            }
            h[0] += a;
            h[1] += b;
            h[2] += c;
            h[3] += d;
            h[4] += e;
            h[5] += f;
            h[6] += g;
            h[7] += hh;
        }
    };

    // HMAC-SHA256 nach RFC 2104. Signatur gleich der mbedtls-Variante der Firmware (HmacFn).
    inline void HmacSha256Portable(const uint8_t *key, size_t keyLen, const uint8_t *msg, size_t msgLen, uint8_t out[32])
    {
        uint8_t k0[64]{};
        if (keyLen > 64)
        {
            Sha256 s;
            s.Update(key, keyLen);
            s.Final(k0);
        }
        else
        {
            std::memcpy(k0, key, keyLen);
        }
        uint8_t pad[64];
        for (int i = 0; i < 64; i++)
            pad[i] = k0[i] ^ 0x36;
        uint8_t inner[32];
        Sha256 si;
        si.Update(pad, 64);
        si.Update(msg, msgLen);
        si.Final(inner);
        for (int i = 0; i < 64; i++)
            pad[i] = k0[i] ^ 0x5c;
        Sha256 so;
        so.Update(pad, 64);
        so.Update(inner, 32);
        so.Final(out);
    }

    using HmacFn = void (*)(const uint8_t *key, size_t keyLen, const uint8_t *msg, size_t msgLen, uint8_t out[32]);

    // K_s = HMAC-SHA256(Hausschluessel, "sensact-udp" || Station als u16 little endian)
    inline Key DeriveStationKey(const Key &houseKey, uint16_t station, HmacFn hmac = HmacSha256Portable)
    {
        uint8_t msg[11 + 2];
        std::memcpy(msg, "sensact-udp", 11);
        msg[11] = (uint8_t)station;
        msg[12] = (uint8_t)(station >> 8);
        Key k{};
        hmac(houseKey.data(), houseKey.size(), msg, sizeof msg, k.data());
        return k;
    }

    // Vergleich in konstanter Zeit (kein Abbruch beim ersten Unterschied)
    inline bool ConstantTimeEqual(const uint8_t *a, const uint8_t *b, size_t len)
    {
        uint8_t d = 0;
        for (size_t i = 0; i < len; i++)
            d |= a[i] ^ b[i];
        return d == 0;
    }

    // ------------------------------------------------------------------------------ Kodieren/Dekodieren

    inline void PutU16(uint8_t *p, uint16_t v)
    {
        p[0] = (uint8_t)v;
        p[1] = (uint8_t)(v >> 8);
    }
    inline void PutU32(uint8_t *p, uint32_t v)
    {
        for (int i = 0; i < 4; i++)
            p[i] = (uint8_t)(v >> (8 * i));
    }
    inline uint16_t GetU16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
    inline uint32_t GetU32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

    // Schreibt ein vollstaendiges, signiertes Paket. Rueckgabe: Laenge, 0 bei ungueltigen Argumenten
    // (zu viele Frames, Frame laenger als 8 Byte, Puffer zu klein).
    inline size_t Encode(const Header &h, const Frame *frames, size_t frameCount, const Key &key, uint8_t *out, size_t outCap, HmacFn hmac = HmacSha256Portable)
    {
        if (frameCount > MAX_FRAMES)
            return 0;
        size_t need = HEADER_LEN + MAC_LEN;
        for (size_t i = 0; i < frameCount; i++)
        {
            if (frames[i].len > 8)
                return 0;
            need += 5 + frames[i].len;
        }
        if (outCap < need)
            return 0;
        out[0] = MAGIC0;
        out[1] = MAGIC1;
        out[2] = VERSION;
        out[3] = 0;
        PutU16(out + 4, h.src);
        PutU16(out + 6, h.dst);
        PutU32(out + 8, h.bootCounter);
        PutU32(out + 12, h.seq);
        out[16] = (uint8_t)frameCount;
        size_t pos = HEADER_LEN;
        for (size_t i = 0; i < frameCount; i++)
        {
            PutU32(out + pos, frames[i].id & CAN_ID_MASK);
            out[pos + 4] = frames[i].len;
            std::memcpy(out + pos + 5, frames[i].data, frames[i].len);
            pos += 5 + frames[i].len;
        }
        uint8_t mac[32];
        hmac(key.data(), key.size(), out, pos, mac);
        std::memcpy(out + pos, mac, MAC_LEN);
        return pos + MAC_LEN;
    }

    enum class DecodeResult : uint8_t
    {
        OK,
        TOO_SHORT,
        BAD_MAGIC,
        BAD_VERSION,
        BAD_LENGTH,
        BAD_FRAME,
        BAD_MAC,
    };

    inline const char *ToString(DecodeResult r)
    {
        switch (r)
        {
        case DecodeResult::OK: return "OK";
        case DecodeResult::TOO_SHORT: return "too short";
        case DecodeResult::BAD_MAGIC: return "bad magic";
        case DecodeResult::BAD_VERSION: return "bad version";
        case DecodeResult::BAD_LENGTH: return "bad length";
        case DecodeResult::BAD_FRAME: return "bad frame";
        case DecodeResult::BAD_MAC: return "bad MAC";
        }
        return "?";
    }

    // Liest nur den Kopf (ohne Pruefung der Signatur) -- der Empfaenger sucht damit den Schluessel der
    // Quellstation. Den Inhalt erst nach Verify/DecodeVerified verwenden.
    inline DecodeResult PeekHeader(const uint8_t *p, size_t len, Header &h)
    {
        if (len < HEADER_LEN + MAC_LEN)
            return DecodeResult::TOO_SHORT;
        if (p[0] != MAGIC0 || p[1] != MAGIC1)
            return DecodeResult::BAD_MAGIC;
        if (p[2] != VERSION)
            return DecodeResult::BAD_VERSION;
        h.src = GetU16(p + 4);
        h.dst = GetU16(p + 6);
        h.bootCounter = GetU32(p + 8);
        h.seq = GetU32(p + 12);
        h.frameCount = p[16];
        if (h.frameCount > MAX_FRAMES)
            return DecodeResult::BAD_LENGTH;
        return DecodeResult::OK;
    }

    // Prueft Aufbau und Signatur und liefert Kopf und Frames. frames muss MAX_FRAMES Platz haben.
    inline DecodeResult DecodeVerified(const uint8_t *p, size_t len, const Key &key, Header &h, Frame *frames, HmacFn hmac = HmacSha256Portable)
    {
        DecodeResult r = PeekHeader(p, len, h);
        if (r != DecodeResult::OK)
            return r;
        size_t pos = HEADER_LEN;
        for (size_t i = 0; i < h.frameCount; i++)
        {
            if (pos + 5 > len - MAC_LEN)
                return DecodeResult::BAD_LENGTH;
            uint8_t flen = p[pos + 4];
            if (flen > 8)
                return DecodeResult::BAD_FRAME;
            if (pos + 5 + flen > len - MAC_LEN)
                return DecodeResult::BAD_LENGTH;
            pos += 5 + flen;
        }
        if (pos != len - MAC_LEN)
            return DecodeResult::BAD_LENGTH;
        uint8_t mac[32];
        hmac(key.data(), key.size(), p, pos, mac);
        if (!ConstantTimeEqual(mac, p + pos, MAC_LEN))
            return DecodeResult::BAD_MAC;
        pos = HEADER_LEN;
        for (size_t i = 0; i < h.frameCount; i++)
        {
            uint32_t id = GetU32(p + pos);
            if (id & ~CAN_ID_MASK)
                return DecodeResult::BAD_FRAME;
            frames[i].id = id;
            frames[i].len = p[pos + 4];
            std::memset(frames[i].data, 0, 8);
            std::memcpy(frames[i].data, p + pos + 5, frames[i].len);
            pos += 5 + frames[i].len;
        }
        return DecodeResult::OK;
    }

    // ------------------------------------------------------------------------------ Replay-Schutz

    // Letztes angenommenes (bootCounter, seq) einer Gegenstelle. Angenommen wird nur, was
    // lexikographisch STRENG groesser ist: Doppelte und alte Pakete werden verworfen (ein TOGGLE darf
    // nicht zweimal wirken). Erst NACH der Signaturpruefung aufrufen.
    struct ReplayGuard
    {
        bool valid{false};
        uint32_t bootCounter{0};
        uint32_t seq{0};

        bool WouldAccept(uint32_t boot, uint32_t s) const
        {
            if (!valid)
                return true;
            if (boot != bootCounter)
                return boot > bootCounter;
            return s > seq;
        }
        bool Accept(uint32_t boot, uint32_t s)
        {
            if (!WouldAccept(boot, s))
                return false;
            valid = true;
            bootCounter = boot;
            seq = s;
            return true;
        }
    };

    // ------------------------------------------------------------------------------ Einordnung

    enum class FrameKind : uint8_t
    {
        APP_COMMAND,
        APP_EVENT,
        APP_STATUS,
        COMMAND_ACK,
        NODE_EVENT,
        NODE_COMMAND,
        NODE_COMMAND_ACK,
        OTHER, // u. a. Payload/Bootloader und unbekannte Typen
    };

    struct FrameInfo
    {
        FrameKind kind;
        uint16_t app;  // App-Nummer bei APP_*/COMMAND_ACK
        uint8_t node;  // eNodeID bei NODE_*
    };

    // Unabhaengig vom CAN-ID-Schema der Absender (gleiche Regeln wie cCANMessageBuilderParserDual):
    // altes Schema = nur Kommandos, Typ-Bits 0 und nur in den unteren 10 Bit etwas gesetzt.
    inline FrameInfo Classify(uint32_t id)
    {
        id &= CAN_ID_MASK;
        if ((id & 0x1FFFFC00U) == 0)
            return {FrameKind::APP_COMMAND, (uint16_t)(id & 0x3FF), 0};
        uint16_t app = (uint16_t)((id >> 8) & 0xFFFF);
        uint8_t node = (uint8_t)((id >> 16) & 0xFF);
        switch (id & 0x1F000000U)
        {
        case 0x00000000U: return {FrameKind::NODE_EVENT, 0, node};
        case 0x01000000U: return {FrameKind::APP_EVENT, app, 0};
        case 0x02000000U: return {FrameKind::NODE_COMMAND, 0, node};
        case 0x03000000U: return {FrameKind::NODE_COMMAND_ACK, 0, node};
        case 0x04000000U: return {FrameKind::APP_COMMAND, app, 0};
        case 0x05000000U: return {FrameKind::COMMAND_ACK, app, 0};
        case 0x06000000U: return {FrameKind::APP_STATUS, app, 0};
        default: return {FrameKind::OTHER, 0, 0};
        }
    }

    inline bool Contains(const uint16_t *list, size_t count, uint16_t v)
    {
        for (size_t i = 0; i < count; i++)
            if (list[i] == v)
                return true;
        return false;
    }

    // Was ein Blatt ueber die Bruecke auf den CAN-Bus (und zu den anderen Blaettern) schicken darf
    // (geprueft im Gateway). Listen kommen vom Builder aus dem Hausmodell.
    struct LeafPolicy
    {
        uint8_t nodeIndex;          // eNodeID des Blattes (Node-Events)
        const uint16_t *sourceApps; // Apps auf dem Blatt: deren Status/Events/Quittungen
        size_t sourceAppCount;
        const uint16_t *targetApps; // Apps, die eine App des Blattes als Ziel nennt
        size_t targetAppCount;
    };

    // denyApps: Apps mit bridgeCommands="deny" (Hausmodell) -- Kommandos an sie gehen in keiner
    // Richtung ueber die Bruecke.
    inline bool AllowedFromLeaf(uint32_t id, const LeafPolicy &p, const uint16_t *denyApps, size_t denyCount)
    {
        FrameInfo f = Classify(id);
        switch (f.kind)
        {
        case FrameKind::APP_STATUS:
        case FrameKind::APP_EVENT:
        case FrameKind::COMMAND_ACK:
            return Contains(p.sourceApps, p.sourceAppCount, f.app);
        case FrameKind::APP_COMMAND:
            return Contains(p.targetApps, p.targetAppCount, f.app) && !Contains(denyApps, denyCount, f.app);
        case FrameKind::NODE_EVENT:
            return f.node == p.nodeIndex;
        default:
            return false; // NodeCommand/-Ack, Bootloader, Unbekanntes: nie ueber die Bruecke
        }
    }

    // Was vom CAN-Bus (bzw. von einem anderen Blatt) zu einem Blatt geht -- geprueft im Gateway beim
    // Senden und noch einmal im Blatt beim Empfang.
    inline bool AllowedToLeaf(uint32_t id, const uint16_t *denyApps, size_t denyCount)
    {
        FrameInfo f = Classify(id);
        switch (f.kind)
        {
        case FrameKind::APP_COMMAND:
            return !Contains(denyApps, denyCount, f.app);
        case FrameKind::APP_STATUS:
        case FrameKind::APP_EVENT:
        case FrameKind::COMMAND_ACK:
        case FrameKind::NODE_EVENT:
            return true;
        default:
            return false;
        }
    }

    // ------------------------------------------------------------------------------ Ratenbegrenzung

    // Token-Bucket in Millisekunden-Zeit: rate Frames/s, hoechstens burst auf einmal.
    class TokenBucket
    {
    public:
        TokenBucket(uint32_t ratePerSecond = 50, uint32_t burst = 20) : rate(ratePerSecond), burst(burst), tokensMilli(burst * 1000) {}
        bool TryTake(int64_t nowMs)
        {
            Refill(nowMs);
            if (tokensMilli < 1000)
                return false;
            tokensMilli -= 1000;
            return true;
        }

    private:
        uint32_t rate;
        uint32_t burst;
        uint64_t tokensMilli; // Tausendstel Token
        int64_t lastMs{INT64_MIN};
        void Refill(int64_t nowMs)
        {
            if (lastMs == INT64_MIN || nowMs < lastMs)
            {
                lastMs = nowMs;
                return;
            }
            uint64_t add = (uint64_t)(nowMs - lastMs) * rate; // ms * Frames/s = Tausendstel Token
            lastMs = nowMs;
            tokensMilli = std::min<uint64_t>((uint64_t)burst * 1000, tokensMilli + add);
        }
    };
}
