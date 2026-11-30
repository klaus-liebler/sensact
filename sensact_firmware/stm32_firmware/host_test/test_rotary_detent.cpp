// Host-Tests fuer src/rotary_detent.hpp: Rastungen eines Drehgebers an einer langen Leitung.
//
// Regression (L3_WORK, 2026-11-29): Drehimpulse kamen manchmal in der falschen Richtung an. Ursache war
// die Kombination aus Zaehlen nur auf Spur A (Encoder-Modus TI1) und einer Rastung "Zaehler / 2
// abgerundet" ohne Hysterese: ein Stoerschritt rueckwaerts an der Ruhelage (0 -> -1 -> 0) ergab eine
// Rastung rueckwaerts und gleich wieder eine vorwaerts. Mit der alten Rechnung schlaegt
// NoiseAtRestIsNoDetent fehl (-1 statt 0).
#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>

#include "rotary_detent.hpp"

using sensact::stm32::RotaryDetent;

namespace {

/// Folge von Zaehlerstaenden relativ zum Start (wie der Timer sie zeigt, modulo 2^16).
std::int32_t feed(RotaryDetent& r, std::uint16_t base, std::initializer_list<int> counts) {
    std::int32_t d = 0;
    for (int c : counts) d = r.update(static_cast<std::uint16_t>(base + c));
    return d;
}

}  // namespace

TEST(RotaryDetent, NoiseAtRestIsNoDetent) {
    RotaryDetent r;
    r.reset(1000);
    // Stoerschritte um die Ruhelage, auch zwei Schritte weit: keine Rastung
    for (int c : {0, -1, 0, 1, 0, -2, -1, 0, 2, 1, 0, -1, 1, 0}) {
        EXPECT_EQ(r.update(static_cast<std::uint16_t>(1000 + c)), 0) << "Zaehler " << c;
    }
}

TEST(RotaryDetent, OldFloorDivisionWouldJumpBackwards) {
    // Zur Dokumentation des alten Fehlers: Zaehler / 2 abgerundet (arithmetisch) bei -1
    const std::int32_t steps = -1;
    EXPECT_EQ(steps >> 1, -1);  // alte Rechnung: eine Rastung rueckwaerts
    RotaryDetent r;
    r.reset(0);
    EXPECT_EQ(r.update(static_cast<std::uint16_t>(-1)), 0);  // neue Rechnung: keine
}

TEST(RotaryDetent, OneDetentEachWay) {
    RotaryDetent r;
    r.reset(500);
    EXPECT_EQ(feed(r, 500, {1, 2, 3, 4}), 1);
    EXPECT_EQ(feed(r, 500, {3, 2, 1, 0}), 0);
    EXPECT_EQ(feed(r, 500, {-1, -2, -3, -4}), -1);
}

TEST(RotaryDetent, GlitchDuringRotationStillOneDetent) {
    RotaryDetent r;
    r.reset(0);
    EXPECT_EQ(feed(r, 0, {1, 2, 1, 2, 3, 2, 3, 4}), 1);
    EXPECT_EQ(feed(r, 0, {5, 4, 5, 4}), 1) << "Rauschen an der neuen Ruhelage";
}

TEST(RotaryDetent, FastTurnBetweenReads) {
    RotaryDetent r;
    r.reset(0);
    EXPECT_EQ(r.update(12), 3);   // drei Rastungen in einem Takt
    EXPECT_EQ(r.update(4), 1);    // zwei zurueck
}

TEST(RotaryDetent, CounterWrapAround) {
    RotaryDetent r;
    r.reset(65534);
    EXPECT_EQ(r.update(2), 1) << "65534 -> 2 sind 4 Schritte vorwaerts, kein Sprung um 65532 zurueck";
    EXPECT_EQ(r.update(65534), 0);
}

TEST(RotaryDetent, ReversalHalfwayFallsBack) {
    RotaryDetent r;
    r.reset(0);
    EXPECT_EQ(feed(r, 0, {1, 2, 3}), 1);  // ab 3 Schritten zaehlt die Rastung
    EXPECT_EQ(feed(r, 0, {2, 1}), 0);     // zurueckgedreht, bevor sie einrastet
}
