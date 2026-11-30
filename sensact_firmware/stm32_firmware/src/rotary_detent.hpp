#pragma once
// Rastungen eines Drehgebers aus dem Zaehler des Timers (Encoder-Modus "Both", x4) - mit Hysterese.
//
// Lange Leitungen zum Drehgeber (L3_WORK): Stoerimpulse und langsame Flanken. Frueher zaehlte der
// Timer nur die Flanken von Spur A (Modus TI1, 2 Schritte je Rastung, Richtung aus dem Pegel von B),
// und die Rastung war schlicht Zaehler / 2 abgerundet: ein einzelner Stoerschritt rueckwaerts an der
// Ruhelage (0 -> -1) war sofort eine Rastung rueckwaerts, der Rueckweg (-1 -> 0) eine vorwaerts - die
// App sah "-1, +1", also einen Ruck in die falsche Richtung.
//   * Quadratur x4: beide Spuren zaehlen in beide Richtungen; ein Stoerimpuls auf einer Spur gibt +1
//     und gleich wieder -1 und hebt sich auf, eine langsame Flanke von B verfaelscht keine Richtung.
//   * Hysterese: eine Rastung (4 Schritte) zaehlt erst, wenn der Zaehler 3 Schritte von der letzten
//     Ruhelage entfernt ist; +-1 und +-2 um die Ruhelage aendern nichts.
// Hardwarefrei (Host-Test host_test/test_rotary_detent.cpp).
#include <cstdint>

namespace sensact::stm32 {

class RotaryDetent {
public:
    static constexpr std::int32_t steps_per_detent = 4;  // eine Quadraturperiode je Rastung
    static constexpr std::int32_t threshold = 3;         // so weit von der Ruhelage: eine Rastung

    /// Ausgangszustand: der aktuelle Zaehlerstand ist die Ruhelage (Rastung 0).
    void reset(std::uint16_t counter) noexcept {
        last_ = counter;
        steps_ = 0;
        detents_ = 0;
    }

    /// Neuer Zaehlerstand (TIMx_CNT, 16 bit, laeuft ueber). Liefert die Rastungen seit reset().
    std::int32_t update(std::uint16_t counter) noexcept {
        steps_ += static_cast<std::int16_t>(static_cast<std::uint16_t>(counter - last_));  // Differenz modulo 2^16
        last_ = counter;
        while (steps_ - steps_per_detent * detents_ >= threshold) ++detents_;
        while (steps_ - steps_per_detent * detents_ <= -threshold) --detents_;
        return detents_;
    }

    [[nodiscard]] std::int32_t detents() const noexcept { return detents_; }

private:
    std::uint16_t last_ = 0;
    std::int32_t steps_ = 0;
    std::int32_t detents_ = 0;
};

}  // namespace sensact::stm32
