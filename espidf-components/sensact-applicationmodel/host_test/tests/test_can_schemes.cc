// CAN-ID-Schemata: cCANMessageBuilderParserDual empfaengt altes und neues Schema und sendet in dem,
// das die Stationskonfiguration vorgibt (s. docs/konzepte/04-kommunikation.md).
#include "TestHelpers.hh"
#include "can_message_builder_parser.hh"

using namespace sensact;

namespace
{
    CANMessage Frame(uint32_t id, std::initializer_list<uint8_t> data)
    {
        CANMessage m{};
        m.Id = id;
        m.DataLen = 0;
        for (uint8_t b : data) m.Data[m.DataLen++] = b;
        return m;
    }
}

TEST(CanSchemes, OldCommandIsRecognised)
{
    cCANMessageBuilderParserDual p;
    auto m = Frame(0x0BE, {12, 0, 0, 0, 0}); // ON(0) an App 190 im alten Schema
    eCanMessageType t;
    ASSERT_EQ(p.ParseCanMessageType(m, t), ErrorCode::OK);
    EXPECT_EQ(t, eCanMessageType::ApplicationCommand);
    uint16_t app;
    uint8_t cmd;
    p.ParseApplicationCommandMessageId(m, app, cmd);
    EXPECT_EQ(app, 190);
    EXPECT_EQ(cmd, 12);
    EXPECT_EQ(p.GetPayloadLen(m), 4);
    EXPECT_EQ(p.GetPayloadStart(m), &m.Data[1]);
}

TEST(CanSchemes, NewCommandIsRecognised)
{
    cCANMessageBuilderParserDual p;
    auto m = Frame(0x04000000u | (190u << 8) | 12u, {0, 0, 0, 0});
    eCanMessageType t;
    p.ParseCanMessageType(m, t);
    EXPECT_EQ(t, eCanMessageType::ApplicationCommand);
    uint16_t app;
    uint8_t cmd;
    p.ParseApplicationCommandMessageId(m, app, cmd);
    EXPECT_EQ(app, 190);
    EXPECT_EQ(cmd, 12);
    EXPECT_EQ(p.GetPayloadLen(m), 4);
    EXPECT_EQ(p.GetPayloadStart(m), &m.Data[0]);
}

TEST(CanSchemes, NewMessagesNeverLookLikeOldCommands)
{
    // jeder Typ des neuen Schemas, kleinste Nummern: nie ein altes Kommando
    for (uint32_t type = 0x01; type <= 0x1F; type++)
        EXPECT_FALSE(cCANMessageBuilderParserDual::IsOldSchemeCommand(Frame(type << 24, {}))) << type;
    // NodeEvent (Typ 0) einer Station 1..255
    for (uint32_t station = 1; station <= 255; station++)
        EXPECT_FALSE(cCANMessageBuilderParserDual::IsOldSchemeCommand(Frame(station << 16, {}))) << station;
    // Bootloader: NodeCommand/Ack sind in beiden Schemata gleich und kein App-Kommando
    EXPECT_FALSE(cCANMessageBuilderParserDual::IsOldSchemeCommand(Frame(0x02000000u | (5u << 16) | (1u << 8), {})));
}

TEST(CanSchemes, StatusIsParsedAndOnlySentInNewScheme)
{
    cCANMessageBuilderParserDual p;
    const uint8_t payload[8] = {0, 0, 1, 0, 0, 0, 0, 0};
    CANMessage m{};
    EXPECT_NE(p.BuildApplicationStatusMessage(197, 1, payload, 8, m), ErrorCode::OK) << "altes Schema kennt keinen Status";
    p.SetSendNew(true);
    ASSERT_EQ(p.BuildApplicationStatusMessage(197, 1, payload, 8, m), ErrorCode::OK);
    eCanMessageType t;
    p.ParseCanMessageType(m, t);
    EXPECT_EQ(t, eCanMessageType::ApplicationStatus);
    uint16_t app;
    uint8_t st;
    p.ParseApplicationStatusMessageId(m, app, st);
    EXPECT_EQ(app, 197);
    EXPECT_EQ(st, 1);
}

TEST(CanSchemes, CommandsAreSentInTheConfiguredScheme)
{
    cCANMessageBuilderParserDual p;
    const uint8_t payload[4] = {0, 0, 0, 0};
    CANMessage m{};
    ASSERT_EQ(p.BuildApplicationCommandMessage(190, 12, payload, 4, m), ErrorCode::OK);
    EXPECT_EQ(m.Id, 0x0BEu);
    EXPECT_EQ(m.Data[0], 12);
    p.SetSendNew(true);
    ASSERT_EQ(p.BuildApplicationCommandMessage(190, 12, payload, 4, m), ErrorCode::OK);
    EXPECT_EQ(m.Id, 0x04000000u | (190u << 8) | 12u);
    // und der Empfaenger (gleich welche Einstellung) versteht beide
    cCANMessageBuilderParserDual rx;
    uint16_t app;
    uint8_t cmd;
    eCanMessageType t;
    rx.ParseCanMessageType(m, t);
    rx.ParseApplicationCommandMessageId(m, app, cmd);
    EXPECT_EQ(t, eCanMessageType::ApplicationCommand);
    EXPECT_EQ(app, 190);
    EXPECT_EQ(cmd, 12);
}
