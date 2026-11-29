// Host-Tests fuer boot/boot_sender.hpp: der Sende-Automat des ESP32-Gateways gegen den echten
// Empfangsautomaten des Bootloaders (Session<FakeFlash>) an einem simulierten Bus, mit verlorenen
// Frames und Antworten, vollem TX-Puffer, unkonfigurierter Station, falscher Station und einer
// Station ohne Bootloader. Simulierte Zeit in 1-ms-Schritten.
#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <vector>

#include "boot_protocol.hpp"
#include "boot_sender.hpp"
#include "boot_test_support.hpp"

using namespace sensact::boot;
using sensact::boot::test::FakeFlash;
using sensact::boot::test::make_image;

namespace {

/// Eine Station am Bus: laeuft ihre Firmware, startet START_IAP an ihre Knoten-App den Bootloader
/// (der meldet sich mit HELLO); START im Bootloader startet die Firmware wieder.
struct Station {
    FakeFlash flash;
    std::uint8_t node;
    bool app_valid;
    std::uint32_t app_crc;
    bool answers_iap = true;  ///< false: Firmware kaputt, START_IAP verhallt
    std::optional<Session<FakeFlash>> boot;
    int starts = 0;           ///< so oft hat der Bootloader die Firmware gestartet

    Station(std::uint8_t n, bool valid, std::uint32_t crc) : node(n), app_valid(valid), app_crc(crc) {}

    /// Bootloader nach einem Reset (stay = per START_IAP verlangt): meldet sich mit HELLO.
    Frame reset_into_bootloader(bool stay) {
        boot.emplace(flash, node, app_valid, app_crc, stay);
        return boot->hello();
    }

    void receive(const Frame& f, std::vector<Frame>& replies) {
        if (!boot) {
            if (answers_iap && f.id == node && f.length >= 1 && f.data[0] == app_cmd_start_iap) {
                replies.push_back(reset_into_bootloader(true));
            }
            return;
        }
        if (!boot->for_us(f)) return;
        Frame r;
        if (boot->handle(f, r)) replies.push_back(r);
        if (boot->start_requested()) {
            ++starts;
            node = boot->node();
            app_valid = boot->app_valid();
            boot.reset();  // die Firmware laeuft wieder
        }
    }
};

/// Der Bus zwischen Gateway (Sender) und Station; drop_to/drop_from: true = Frame verloren.
struct Bus {
    explicit Bus(Station& s) : station(s) {}
    Station& station;
    std::vector<Frame> wire;  ///< vom Gateway gesendet, noch nicht zugestellt
    int tx_per_tick = 1000;   ///< so viele Frames nimmt der TX-Puffer je ms
    int tx_this_tick = 0;
    int sent = 0;
    std::function<bool(const Frame&)> drop_to = [](const Frame&) { return false; };
    std::function<bool(const Frame&)> drop_from = [](const Frame&) { return false; };
    std::vector<std::pair<std::uint32_t, Frame>> spontaneous;  ///< (Zeit, Frame) von der Station, z. B. HELLO nach Einschalten

    static bool send(void* ctx, const Frame& f) {
        auto* b = static_cast<Bus*>(ctx);
        if (b->tx_this_tick >= b->tx_per_tick) return false;
        ++b->tx_this_tick;
        ++b->sent;
        b->wire.push_back(f);
        return true;
    }

    /// Bis der Sender fertig ist (oder limit_ms). Ergebnis: Endzustand.
    SendState run(Sender& s, std::uint32_t now, std::uint32_t limit_ms = 120'000) {
        for (std::uint32_t t = now; t < now + limit_ms && s.busy(); ++t) {
            tx_this_tick = 0;
            std::vector<Frame> replies;
            for (auto it = spontaneous.begin(); it != spontaneous.end();) {
                if (it->first <= t) {
                    replies.push_back(it->second);
                    it = spontaneous.erase(it);
                } else {
                    ++it;
                }
            }
            s.poll(t);
            // zustellen, bis es still ist (Antworten loesen sofort neue Frames aus)
            for (int round = 0; round < 1000 && (!wire.empty() || !replies.empty()); ++round) {
                std::vector<Frame> delivered;
                delivered.swap(wire);
                for (const auto& f : delivered) {
                    if (!drop_to(f)) station.receive(f, replies);
                }
                std::vector<Frame> back;
                back.swap(replies);
                for (const auto& r : back) {
                    if (!drop_from(r)) s.on_frame(r, t);
                }
            }
        }
        return s.state();
    }
};

std::uint32_t crc_of(const std::vector<std::uint8_t>& img) {
    return image_crc(img.data(), static_cast<std::uint32_t>(img.size()));
}

std::uint8_t cmd_of(const Frame& f) { return static_cast<std::uint8_t>((f.id >> 8) & 0xFF); }

}  // namespace

TEST(Sender, ChecksThePackageLikeTheTool) {
    AppHeader h{};
    SenderText why;
    auto img = make_image(5000, 5);
    EXPECT_TRUE(Sender::check(img.data(), 5000, h, why));
    EXPECT_EQ(h.node, 5);
    EXPECT_STREQ(h.name, "SNSCT_L1_LVNG_UP");

    EXPECT_FALSE(Sender::check(img.data(), 100, h, why));
    EXPECT_STREQ(why.c_str(), "Datei zu kurz fuer einen Image-Kopf");

    auto longer = img;
    longer.push_back(0);  // Datei laenger als im Kopf
    EXPECT_FALSE(Sender::check(longer.data(), static_cast<std::uint32_t>(longer.size()), h, why));
    EXPECT_STREQ(why.c_str(), "Laenge im Kopf 5000, Datei 5001 (hoechstens 114688) - Paket nicht versiegelt?");

    auto corrupt = img;
    corrupt[4000] ^= 1;
    EXPECT_FALSE(Sender::check(corrupt.data(), 5000, h, why));
    EXPECT_STREQ(why.c_str(), "CRC des Pakets falsch - Paket beschaedigt oder nicht versiegelt");

    std::vector<std::uint8_t> erased(5000, 0xFF);
    EXPECT_FALSE(Sender::check(erased.data(), 5000, h, why));
    EXPECT_STREQ(why.c_str(), "kein sensact-Stationspaket (Image-Kopf fehlt)");

    Bus* none = nullptr;
    Sender s(Bus::send, none);
    EXPECT_FALSE(s.start(corrupt.data(), 5000, -1, false, 0));
    EXPECT_EQ(s.state(), SendState::Failed);
}

TEST(Sender, ChecksAnF407Package) {
    AppHeader h{};
    SenderText why;
    auto img = make_image(200'000, 3, 7, layout_sensacths08);  // groesser als der ganze F103-Bereich
    EXPECT_TRUE(Sender::check(img.data(), 200'000, h, why)) << why.c_str();
    EXPECT_EQ(h.board, board_sensacths08);
    EXPECT_EQ(h.node, 3);

    // Kopf an der Stelle des anderen Boards: abgelehnt
    auto moved = make_image(5000, 3, 7, layout_sensacths08);
    std::memcpy(&moved[0x100], &moved[0x200], sizeof(AppHeader));
    std::memset(&moved[0x200], 0, sizeof(AppHeader));
    EXPECT_FALSE(Sender::check(moved.data(), 5000, h, why));
    EXPECT_STREQ(why.c_str(), "Image-Kopf bei +256, Board 2 hat ihn bei +512");

    auto too_big = make_image(layout_sensacths08.app_max_size() + 4, 3, 7, layout_sensacths08);
    EXPECT_FALSE(Sender::check(too_big.data(), static_cast<std::uint32_t>(too_big.size()), h, why));
}

TEST(Sender, FlashesAStationThatRunsItsFirmware) {
    auto img = make_image(54'321, 5, 3);
    Station st(5, true, 0x1111'1111);  // andere Firmware
    Bus bus(st);
    Sender s(Bus::send, &bus);
    ASSERT_TRUE(s.start(img.data(), static_cast<std::uint32_t>(img.size()), -1, false, 0)) << s.error();
    EXPECT_EQ(bus.run(s, 0), SendState::Done) << s.error();
    EXPECT_FALSE(s.up_to_date());
    EXPECT_EQ(s.bytes_done(), img.size());
    EXPECT_EQ(0, std::memcmp(st.flash.mem.data(), img.data(), img.size()));
    EXPECT_EQ(st.flash.erases, 54);
    EXPECT_EQ(st.starts, 1);
    EXPECT_TRUE(st.app_valid);
    EXPECT_EQ(s.repeated_windows(), 0u);
    // HELLO kam mit "per START_IAP verlangt"
    EXPECT_EQ(s.bootloader_info()[2] & info_stay_requested, info_stay_requested);
}

TEST(Sender, LostFramesAndAcknowledgementsAreRepeated) {
    auto img = make_image(20'003, 5, 9);  // ungerade Laenge: letzter Frame kurz
    Station st(5, true, 0);
    Bus bus(st);
    int to = 0, from = 0;
    bus.drop_to = [&](const Frame& f) { return cmd_of(f) == 0x13 && ++to % 37 == 0; };
    bus.drop_from = [&](const Frame& f) { return cmd_of(f) == 0x13 && ++from % 5 == 0; };
    Sender s(Bus::send, &bus);
    ASSERT_TRUE(s.start(img.data(), static_cast<std::uint32_t>(img.size()), -1, false, 0));
    EXPECT_EQ(bus.run(s, 0), SendState::Done) << s.error();
    EXPECT_GT(s.repeated_windows(), 10u);
    EXPECT_EQ(0, std::memcmp(st.flash.mem.data(), img.data(), img.size()));
    EXPECT_EQ(st.starts, 1);
}

TEST(Sender, FullTxBufferOnlyDelays) {
    auto img = make_image(9'000, 5, 4);
    Station st(5, false, 0);
    Bus bus(st);
    bus.tx_per_tick = 3;  // ein Fenster braucht mehrere poll()
    Sender s(Bus::send, &bus);
    ASSERT_TRUE(s.start(img.data(), static_cast<std::uint32_t>(img.size()), -1, false, 0));
    EXPECT_EQ(bus.run(s, 0), SendState::Done) << s.error();
    EXPECT_EQ(s.repeated_windows(), 0u);
    EXPECT_EQ(0, std::memcmp(st.flash.mem.data(), img.data(), img.size()));
}

TEST(Sender, SameFirmwareIsOnlyStarted) {
    auto img = make_image(8'000, 5);
    Station st(5, true, crc_of(img));
    Bus bus(st);
    Sender s(Bus::send, &bus);
    ASSERT_TRUE(s.start(img.data(), static_cast<std::uint32_t>(img.size()), -1, false, 0));
    EXPECT_EQ(bus.run(s, 0), SendState::Done) << s.error();
    EXPECT_TRUE(s.up_to_date());
    EXPECT_EQ(st.flash.erases, 0);
    EXPECT_EQ(st.starts, 1);
    EXPECT_LT(bus.sent, 5);  // START_IAP, QUERY, START
}

TEST(Sender, ForceTransfersTheSameFirmwareAgain) {
    auto img = make_image(8'000, 5);
    Station st(5, true, crc_of(img));
    Bus bus(st);
    Sender s(Bus::send, &bus);
    ASSERT_TRUE(s.start(img.data(), static_cast<std::uint32_t>(img.size()), -1, true, 0));
    EXPECT_EQ(bus.run(s, 0), SendState::Done) << s.error();
    EXPECT_FALSE(s.up_to_date());
    EXPECT_EQ(st.flash.erases, 8);
}

TEST(Sender, UnconfiguredStationTakesTheStationOfThePackage) {
    // Station ohne gueltige Firmware: meldet sich als 255, kein START_IAP; sie wird von Hand aus- und
    // eingeschaltet (HELLO nach 4 s)
    auto img = make_image(6'000, 6, 5);
    Station st(node_unconfigured, false, 0);
    Bus bus(st);
    bus.spontaneous.push_back({4'000, st.reset_into_bootloader(false)});
    Sender s(Bus::send, &bus);
    ASSERT_TRUE(s.start(img.data(), static_cast<std::uint32_t>(img.size()), node_unconfigured, false, 0));
    EXPECT_EQ(bus.run(s, 0), SendState::Done) << s.error();
    EXPECT_EQ(s.node(), 6);
    EXPECT_EQ(st.node, 6);
    EXPECT_EQ(st.starts, 1);
    EXPECT_EQ(0, std::memcmp(st.flash.mem.data(), img.data(), img.size()));
}

TEST(Sender, BootloaderAlreadyWaitingIsFoundByQuery) {
    // frueheres START_IAP: der Bootloader wartet schon, ein HELLO kommt nicht mehr
    auto img = make_image(3'000, 5);
    Station st(5, true, 0);
    st.answers_iap = false;
    (void)st.reset_into_bootloader(true);
    Bus bus(st);
    Sender s(Bus::send, &bus, SenderTiming{.wait_hello_ms = 2'000});
    ASSERT_TRUE(s.start(img.data(), static_cast<std::uint32_t>(img.size()), -1, false, 0));
    EXPECT_EQ(bus.run(s, 0), SendState::Done) << s.error();
    EXPECT_EQ(0, std::memcmp(st.flash.mem.data(), img.data(), img.size()));
}

TEST(Sender, WrongStationIsRefusedBeforeErasing) {
    auto img = make_image(5'000, 6);  // Paket der Kueche ...
    Station st(5, true, 0);           // ... an das Wohnzimmer
    Bus bus(st);
    Sender s(Bus::send, &bus);
    ASSERT_TRUE(s.start(img.data(), static_cast<std::uint32_t>(img.size()), 5, false, 0));
    EXPECT_EQ(bus.run(s, 0), SendState::Failed);
    EXPECT_STREQ(s.error(), "BEGIN abgelehnt: WRONG_NODE");
    EXPECT_EQ(st.flash.erases, 0);
    EXPECT_TRUE(st.app_valid);
}

TEST(Sender, NoBootloaderEndsWithATimeout) {
    auto img = make_image(5'000, 5);
    Station st(5, true, 0);
    st.answers_iap = false;  // Firmware antwortet nicht, kein Bootloader
    Bus bus(st);
    Sender s(Bus::send, &bus);
    ASSERT_TRUE(s.start(img.data(), static_cast<std::uint32_t>(img.size()), -1, false, 1'000));
    EXPECT_EQ(bus.run(s, 1'000), SendState::Failed);
    EXPECT_STREQ(s.error(), "Station 5: kein Bootloader gemeldet");
    EXPECT_EQ(bus.sent, 2);  // START_IAP und das QUERY nach 15 s
}

TEST(Sender, SilentBootloaderAfterBeginEndsWithATimeout) {
    auto img = make_image(5'000, 5);
    Station st(5, true, 0);
    Bus bus(st);
    bool begun = false;
    bus.drop_to = [&](const Frame& f) {  // nach BEGIN ist der Bus tot
        if (cmd_of(f) == 0x12) begun = true;
        return begun && cmd_of(f) == 0x13;
    };
    Sender s(Bus::send, &bus);
    ASSERT_TRUE(s.start(img.data(), static_cast<std::uint32_t>(img.size()), -1, false, 0));
    EXPECT_EQ(bus.run(s, 0), SendState::Failed);
    EXPECT_STREQ(s.error(), "DATA: keine Antwort nach Frame 0 (10 Wiederholungen)");
    EXPECT_EQ(s.repeated_windows(), 10u);
}

TEST(Sender, FlashErrorIsReported) {
    auto img = make_image(3'000, 5);
    Station st(5, true, 0);
    st.flash.fail_program = true;
    Bus bus(st);
    Sender s(Bus::send, &bus);
    ASSERT_TRUE(s.start(img.data(), static_cast<std::uint32_t>(img.size()), -1, false, 0));
    EXPECT_EQ(bus.run(s, 0), SendState::Failed);
    EXPECT_STREQ(s.error(), "DATA abgelehnt bei Frame 0: FLASH_ERROR");
}

TEST(Sender, WrongProtocolVersionIsRefused) {
    auto img = make_image(3'000, 5);
    Station st(5, true, 0);
    st.answers_iap = false;
    Bus bus(st);
    Frame hello = Session<FakeFlash>(st.flash, 5, true, 0, true).hello();
    hello.data[0] = PROTOCOL_VERSION + 1;
    bus.spontaneous.push_back({10, hello});
    Sender s(Bus::send, &bus, SenderTiming{.query_ms = 50});
    ASSERT_TRUE(s.start(img.data(), static_cast<std::uint32_t>(img.size()), -1, false, 0));
    EXPECT_EQ(bus.run(s, 0), SendState::Failed);
    EXPECT_STREQ(s.error(), "Station 5: Bootloader mit Protokoll 2, dieses Gateway spricht 1");
}

TEST(Sender, CancelStopsAndAllowsANewStart) {
    auto img = make_image(3'000, 5);
    Station st(5, true, 0);
    Bus bus(st);
    Sender s(Bus::send, &bus);
    ASSERT_TRUE(s.start(img.data(), static_cast<std::uint32_t>(img.size()), -1, false, 0));
    EXPECT_FALSE(s.start(img.data(), static_cast<std::uint32_t>(img.size()), -1, false, 0));  // laeuft schon
    s.cancel();
    EXPECT_EQ(s.state(), SendState::Failed);
    EXPECT_STREQ(s.error(), "abgebrochen");
    st.boot.reset();
    ASSERT_TRUE(s.start(img.data(), static_cast<std::uint32_t>(img.size()), -1, false, 100));
    EXPECT_EQ(bus.run(s, 100), SendState::Done) << s.error();
}
