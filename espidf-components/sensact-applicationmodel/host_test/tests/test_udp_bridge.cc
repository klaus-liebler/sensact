// CAN<->UDP-Bruecke: Protokoll (sensact-middleware/udp_bridge_protocol.hh) -- HMAC, Schluesselableitung,
// Paketformat, Replay-Schutz, Einordnung der CAN-Ids beider Schemata, Weiterleitungsregeln, Ratenbegrenzung.
#include <gtest/gtest.h>
#include <string>
#include <vector>
#include "udp_bridge_protocol.hh"
#include "can_message_builder_parser.hh"

using namespace sensact;
using namespace sensact::udpbridge;

namespace
{
    std::string Hex(const uint8_t *p, size_t n)
    {
        static const char *h = "0123456789abcdef";
        std::string s;
        for (size_t i = 0; i < n; i++)
        {
            s += h[p[i] >> 4];
            s += h[p[i] & 15];
        }
        return s;
    }

    std::string HmacHex(const std::vector<uint8_t> &key, const std::string &msg)
    {
        uint8_t out[32];
        HmacSha256Portable(key.data(), key.size(), (const uint8_t *)msg.data(), msg.size(), out);
        return Hex(out, 32);
    }

    Key TestKey(uint8_t seed)
    {
        Key k{};
        for (size_t i = 0; i < k.size(); i++)
            k[i] = (uint8_t)(seed + i * 7);
        return k;
    }

    Frame F(uint32_t id, std::initializer_list<uint8_t> data)
    {
        Frame f{};
        f.id = id;
        f.len = (uint8_t)data.size();
        std::copy(data.begin(), data.end(), f.data);
        return f;
    }
}

// ------------------------------------------------------------------------------------- SHA-256/HMAC

TEST(UdpBridgeCrypto, Sha256KnownAnswers)
{
    uint8_t out[32];
    Sha256 s;
    s.Final(out);
    EXPECT_EQ(Hex(out, 32), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    s.Reset();
    s.Update((const uint8_t *)"abc", 3);
    s.Final(out);
    EXPECT_EQ(Hex(out, 32), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    // zwei Bloecke, Grenze genau in der Auffuellung
    s.Reset();
    std::string m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    s.Update((const uint8_t *)m.data(), m.size());
    s.Final(out);
    EXPECT_EQ(Hex(out, 32), "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

// RFC 4231
TEST(UdpBridgeCrypto, HmacSha256Rfc4231)
{
    EXPECT_EQ(HmacHex(std::vector<uint8_t>(20, 0x0b), "Hi There"),
              "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    EXPECT_EQ(HmacHex({'J', 'e', 'f', 'e'}, "what do ya want for nothing?"),
              "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    // Schluessel laenger als ein Block (131 Byte 0xaa)
    EXPECT_EQ(HmacHex(std::vector<uint8_t>(131, 0xaa), "Test Using Larger Than Block-Size Key - Hash Key First"),
              "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
}

// Gleicher Wert wie im Builder (modellib UdpBridgePlan.DeriveStationKey, s. dortigen Test-Vektor)
TEST(UdpBridgeCrypto, StationKeyDerivation)
{
    Key house{};
    for (size_t i = 0; i < house.size(); i++)
        house[i] = (uint8_t)i;
    Key k2 = DeriveStationKey(house, 2);
    uint8_t msg[13] = {'s', 'e', 'n', 's', 'a', 'c', 't', '-', 'u', 'd', 'p', 2, 0};
    uint8_t expected[32];
    HmacSha256Portable(house.data(), house.size(), msg, sizeof msg, expected);
    EXPECT_EQ(Hex(k2.data(), 32), Hex(expected, 32));
    EXPECT_EQ(Hex(k2.data(), 32), "428113e43654e1945d38261d65d56ec17367dca1c80426000cbe3210584734a4");
    EXPECT_NE(Hex(DeriveStationKey(house, 4).data(), 32), Hex(k2.data(), 32));
    EXPECT_NE(Hex(DeriveStationKey(house, 2 + 256).data(), 32), Hex(k2.data(), 32));
}

// ------------------------------------------------------------------------------------- Paket

TEST(UdpBridgePacket, RoundTrip)
{
    Key key = TestKey(1);
    Frame frames[3] = {F(0x00000105, {0x01}), F(0x06016A00, {1, 2, 3, 4, 5, 6, 7, 8}), F(0x01016A02, {})};
    Header h{2, 1, 7, 42, 3};
    uint8_t buf[MAX_PACKET_LEN];
    size_t n = Encode(h, frames, 3, key, buf, sizeof buf);
    ASSERT_EQ(n, HEADER_LEN + (5 + 1) + (5 + 8) + (5 + 0) + MAC_LEN);
    EXPECT_EQ(buf[0], 'S');
    EXPECT_EQ(buf[1], 'B');
    EXPECT_EQ(buf[4], 2);
    EXPECT_EQ(buf[6], 1);

    Header peek{};
    ASSERT_EQ(PeekHeader(buf, n, peek), DecodeResult::OK);
    EXPECT_EQ(peek.src, 2);
    Header d{};
    Frame out[MAX_FRAMES];
    ASSERT_EQ(DecodeVerified(buf, n, key, d, out), DecodeResult::OK);
    EXPECT_EQ(d.src, 2);
    EXPECT_EQ(d.dst, 1);
    EXPECT_EQ(d.bootCounter, 7u);
    EXPECT_EQ(d.seq, 42u);
    ASSERT_EQ(d.frameCount, 3);
    for (int i = 0; i < 3; i++)
    {
        EXPECT_EQ(out[i].id, frames[i].id);
        ASSERT_EQ(out[i].len, frames[i].len);
        EXPECT_EQ(0, std::memcmp(out[i].data, frames[i].data, frames[i].len));
    }
}

TEST(UdpBridgePacket, KeepaliveWithoutFrames)
{
    Key key = TestKey(3);
    Header h{4, 1, 1, 1, 0};
    uint8_t buf[MAX_PACKET_LEN];
    size_t n = Encode(h, nullptr, 0, key, buf, sizeof buf);
    ASSERT_EQ(n, HEADER_LEN + MAC_LEN);
    Header d{};
    Frame out[MAX_FRAMES];
    EXPECT_EQ(DecodeVerified(buf, n, key, d, out), DecodeResult::OK);
    EXPECT_EQ(d.frameCount, 0);
}

TEST(UdpBridgePacket, EveryBitFlipIsRejected)
{
    Key key = TestKey(5);
    Frame frames[1] = {F(0x04016A01, {0x10, 0x20})};
    uint8_t buf[MAX_PACKET_LEN];
    size_t n = Encode(Header{2, 1, 9, 10, 1}, frames, 1, key, buf, sizeof buf);
    ASSERT_GT(n, 0u);
    for (size_t i = 0; i < n; i++)
    {
        for (int b = 0; b < 8; b++)
        {
            uint8_t copy[MAX_PACKET_LEN];
            std::memcpy(copy, buf, n);
            copy[i] ^= (uint8_t)(1 << b);
            Header d{};
            Frame out[MAX_FRAMES];
            EXPECT_NE(DecodeVerified(copy, n, key, d, out), DecodeResult::OK) << "byte " << i << " bit " << b;
        }
    }
}

TEST(UdpBridgePacket, WrongKeyAndTruncationRejected)
{
    Frame frames[1] = {F(0x123, {1})};
    uint8_t buf[MAX_PACKET_LEN];
    size_t n = Encode(Header{2, 1, 1, 1, 1}, frames, 1, TestKey(7), buf, sizeof buf);
    Header d{};
    Frame out[MAX_FRAMES];
    EXPECT_EQ(DecodeVerified(buf, n, TestKey(8), d, out), DecodeResult::BAD_MAC);
    for (size_t len = 0; len < n; len++)
        EXPECT_NE(DecodeVerified(buf, len, TestKey(7), d, out), DecodeResult::OK) << len;
    // ein Byte zu viel
    buf[n] = 0;
    EXPECT_NE(DecodeVerified(buf, n + 1, TestKey(7), d, out), DecodeResult::OK);
}

TEST(UdpBridgePacket, EncodeRejectsInvalidInput)
{
    Key key = TestKey(1);
    uint8_t buf[MAX_PACKET_LEN];
    Frame tooLong = F(1, {});
    tooLong.len = 9;
    EXPECT_EQ(Encode(Header{}, &tooLong, 1, key, buf, sizeof buf), 0u);
    std::vector<Frame> many(MAX_FRAMES + 1, F(1, {1}));
    EXPECT_EQ(Encode(Header{}, many.data(), many.size(), key, buf, sizeof buf), 0u);
    std::vector<Frame> full(MAX_FRAMES, F(1, {1, 2, 3, 4, 5, 6, 7, 8}));
    EXPECT_EQ(Encode(Header{}, full.data(), full.size(), key, buf, sizeof buf), MAX_PACKET_LEN);
    EXPECT_EQ(Encode(Header{}, full.data(), full.size(), key, buf, MAX_PACKET_LEN - 1), 0u);
}

// ------------------------------------------------------------------------------------- Replay

TEST(UdpBridgeReplay, StrictlyIncreasing)
{
    ReplayGuard g;
    EXPECT_TRUE(g.Accept(5, 1));
    EXPECT_FALSE(g.Accept(5, 1)); // Duplikat
    EXPECT_TRUE(g.Accept(5, 2));
    EXPECT_FALSE(g.Accept(5, 1)); // alt
    EXPECT_TRUE(g.Accept(5, 100)); // Luecke ist ok (verlorene Pakete)
    EXPECT_FALSE(g.Accept(4, 1000)); // alter Start
    EXPECT_TRUE(g.Accept(6, 1));     // Neustart des Absenders
    EXPECT_FALSE(g.Accept(5, 101));
    EXPECT_FALSE(g.WouldAccept(6, 1));
    EXPECT_TRUE(g.WouldAccept(6, 2));
}

// ------------------------------------------------------------------------------------- Einordnung

TEST(UdpBridgeClassify, MatchesBuilderOfBothSchemes)
{
    cCANMessageBuilderParserDual dual;
    CANMessage m{};
    for (bool sendNew : {false, true})
    {
        dual.SetSendNew(sendNew);
        uint8_t p[1] = {1};
        ASSERT_EQ(dual.BuildApplicationCommandMessage(362, 3, p, 1, m), ErrorCode::OK);
        FrameInfo f = Classify(m.Id);
        EXPECT_EQ(f.kind, FrameKind::APP_COMMAND);
        EXPECT_EQ(f.app, 362);
    }
    dual.SetSendNew(true);
    uint8_t p[2] = {0, 0};
    ASSERT_EQ(dual.BuildApplicationStatusMessage(361, 0, p, 2, m), ErrorCode::OK);
    EXPECT_EQ(Classify(m.Id).kind, FrameKind::APP_STATUS);
    EXPECT_EQ(Classify(m.Id).app, 361);
    ASSERT_EQ(dual.BuildApplicationEventMessage(360, 2, p, 0, m), ErrorCode::OK);
    EXPECT_EQ(Classify(m.Id).kind, FrameKind::APP_EVENT);
    EXPECT_EQ(Classify(m.Id).app, 360);
    ASSERT_EQ(dual.BuildCommandAcknowledgeMessage(358, 1, m), ErrorCode::OK);
    EXPECT_EQ(Classify(m.Id).kind, FrameKind::COMMAND_ACK);
    ASSERT_EQ(dual.BuildNodeEventMessage(5, 1, p, 0, m), ErrorCode::OK);
    EXPECT_EQ(Classify(m.Id).kind, FrameKind::NODE_EVENT);
    EXPECT_EQ(Classify(m.Id).node, 5);
    ASSERT_EQ(dual.BuildNodeCommandMessage(3, 1, m), ErrorCode::OK);
    EXPECT_EQ(Classify(m.Id).kind, FrameKind::NODE_COMMAND);
    ASSERT_EQ(dual.BuildNodeCommandAcknowledgeMessage(3, 1, m), ErrorCode::OK);
    EXPECT_EQ(Classify(m.Id).kind, FrameKind::NODE_COMMAND_ACK);
    EXPECT_EQ(Classify(0x1F000000U).kind, FrameKind::OTHER); // Payload/Bootloader
    EXPECT_EQ(Classify(0x07000000U).kind, FrameKind::OTHER);
}

// ------------------------------------------------------------------------------------- Regeln

TEST(UdpBridgePolicy, FromLeaf)
{
    // Blatt SIDEDOOR: Apps 2 (Node), 361, 362; Ziele 362
    const uint16_t src[] = {2, 361, 362};
    const uint16_t tgt[] = {362, 100};
    const uint16_t deny[] = {362};
    LeafPolicy p{5, src, 3, tgt, 2};
    cCANMessageBuilderParserNew n;
    cCANMessageBuilderParserOld oldScheme;
    aCANMessageBuilderParser &o = oldScheme; // Methoden dort privat ueberschrieben
    CANMessage m{};
    uint8_t pl[1] = {0};
    n.BuildApplicationStatusMessage(361, 0, pl, 1, m);
    EXPECT_TRUE(AllowedFromLeaf(m.Id, p, deny, 1));
    n.BuildApplicationStatusMessage(12, 0, pl, 1, m); // fremde App: gefaelschter Status
    EXPECT_FALSE(AllowedFromLeaf(m.Id, p, deny, 1));
    n.BuildApplicationEventMessage(361, 1, pl, 0, m);
    EXPECT_TRUE(AllowedFromLeaf(m.Id, p, deny, 1));
    n.BuildApplicationCommandMessage(100, 3, pl, 0, m);
    EXPECT_TRUE(AllowedFromLeaf(m.Id, p, deny, 1));
    o.BuildApplicationCommandMessage(100, 3, pl, 0, m);
    EXPECT_TRUE(AllowedFromLeaf(m.Id, p, deny, 1));
    n.BuildApplicationCommandMessage(12, 3, pl, 0, m); // kein Ziel des Blattes
    EXPECT_FALSE(AllowedFromLeaf(m.Id, p, deny, 1));
    o.BuildApplicationCommandMessage(12, 3, pl, 0, m);
    EXPECT_FALSE(AllowedFromLeaf(m.Id, p, deny, 1));
    n.BuildApplicationCommandMessage(362, 3, pl, 0, m); // Ziel, aber bridgeCommands="deny"
    EXPECT_FALSE(AllowedFromLeaf(m.Id, p, deny, 1));
    n.BuildNodeEventMessage(5, 1, pl, 0, m);
    EXPECT_TRUE(AllowedFromLeaf(m.Id, p, deny, 1));
    n.BuildNodeEventMessage(6, 1, pl, 0, m); // fremde Station
    EXPECT_FALSE(AllowedFromLeaf(m.Id, p, deny, 1));
    n.BuildNodeCommandMessage(3, 1, m); // Reset einer CAN-Station
    EXPECT_FALSE(AllowedFromLeaf(m.Id, p, deny, 1));
    n.BuildNodeCommandAcknowledgeMessage(5, 1, m);
    EXPECT_FALSE(AllowedFromLeaf(m.Id, p, deny, 1));
    EXPECT_FALSE(AllowedFromLeaf(0x1F000000U | 5, p, deny, 1));
}

TEST(UdpBridgePolicy, ToLeaf)
{
    const uint16_t deny[] = {362};
    cCANMessageBuilderParserNew n;
    cCANMessageBuilderParserOld oldScheme;
    aCANMessageBuilderParser &o = oldScheme; // Methoden dort privat ueberschrieben
    CANMessage m{};
    uint8_t pl[1] = {0};
    n.BuildApplicationCommandMessage(358, 3, pl, 0, m);
    EXPECT_TRUE(AllowedToLeaf(m.Id, deny, 1));
    n.BuildApplicationCommandMessage(362, 3, pl, 0, m);
    EXPECT_FALSE(AllowedToLeaf(m.Id, deny, 1));
    o.BuildApplicationCommandMessage(362, 3, pl, 0, m);
    EXPECT_FALSE(AllowedToLeaf(m.Id, deny, 1));
    n.BuildApplicationStatusMessage(12, 0, pl, 1, m);
    EXPECT_TRUE(AllowedToLeaf(m.Id, deny, 1));
    n.BuildNodeCommandMessage(2, 1, m);
    EXPECT_FALSE(AllowedToLeaf(m.Id, deny, 1));
    EXPECT_FALSE(AllowedToLeaf(0x1F000000U, deny, 1));
}

// ------------------------------------------------------------------------------------- Rate

TEST(UdpBridgeRate, TokenBucket)
{
    TokenBucket b(50, 20);
    int ok = 0;
    for (int i = 0; i < 100; i++)
        ok += b.TryTake(1000) ? 1 : 0;
    EXPECT_EQ(ok, 20); // Burst
    EXPECT_FALSE(b.TryTake(1019));
    EXPECT_TRUE(b.TryTake(1020)); // 20 ms * 50/s = 1 Token
    EXPECT_FALSE(b.TryTake(1020));
    // eine Sekunde spaeter: 50 neue, aber hoechstens burst
    ok = 0;
    for (int i = 0; i < 100; i++)
        ok += b.TryTake(3000) ? 1 : 0;
    EXPECT_EQ(ok, 20);
    // ueber 10 s Dauerlast: rund 50/s
    ok = 0;
    for (int t = 3001; t <= 13000; t++)
        ok += b.TryTake(t) ? 1 : 0;
    EXPECT_NEAR(ok, 500, 2);
}
