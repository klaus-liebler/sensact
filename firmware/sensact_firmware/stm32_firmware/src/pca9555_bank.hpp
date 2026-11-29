#pragma once
// Die PCA9555 einer Station (Tastereingaenge, 16 je Chip) an einem I2C-Bus mit langen Kabeln.
//
// Wie die PCA9685-Bank: der IO-Thread liest alle Chips reihum (service(), alle 10 ms: Input Port 0
// und 1 in einem Transfer), die Apps lesen nur den zuletzt gelesenen Stand (input(), aus dem
// App-Thread). Ein haengender Bus haelt so nie den App-Takt auf; den Bus stellt bei einem Fehler
// schon der I2C-Treiber wieder her (SWRST, neun Takte).
//
// Nichts wird in die Chips geschrieben: nach dem Einschalten sind alle 16 Pins Eingaenge ohne
// Polaritaetsumkehr - auch nach einem Reset des Chips durch eine Stoerung, darum ist das so robust.
// Die Taster schalten gegen GND (Pull-ups auf den Tasterplatinen): Pin low = aktiv. Das passt zur
// ESP32-Basis, die die Umkehr im Chip einstellt (Polarity Inversion 0xFFFF, main/hal/
// board_init_interface.hh) und dann "1 = aktiv" liest.
//
// Ein Chip, der nicht antwortet, meldet alle Eingaenge inaktiv (wie die Altfirmware nach ihren
// Wiederholungen) - ein Taster bleibt so nie "gedrueckt" haengen; ready() zeigt den Fehler an.
// Die INT-Leitungen der Chips (sensactHS08: PE13..PE15) braucht das Polling nicht.
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

#include "rtos/port/stm32/i2c.hpp"
#include <rtos/log/log.hpp>

namespace sensact::stm32 {

struct Pca9555Stats {
    std::uint32_t reads = 0;
    std::uint32_t failures = 0;  ///< fehlgeschlagene Lesetransfers (der Bus wurde jeweils wiederhergestellt)
};

/// `Bus`: I2C-Master (stm32::v1::I2cMaster).
template <class Bus>
class Pca9555Bank {
public:
    static constexpr std::size_t max_chips = 8;  // 0x20..0x27
    static constexpr std::uint8_t reg_input0 = 0x00;
    static constexpr std::uint16_t all_released = 0xFFFF;  // Rohwert: alle Pins high

    /// Chip mit 7-bit-Adresse anmelden (Reihenfolge = Chip-Index im Hausmodell, "IN0", "IN1", ...).
    /// Nur vor dem ersten service().
    bool add(std::uint8_t address) noexcept {
        if (count_ == max_chips) return false;
        chips_[count_++].address = address;
        return true;
    }
    [[nodiscard]] std::size_t count() const noexcept { return count_; }

    /// Eingang `bit` (0..15: IO0_0..IO0_7, IO1_0..IO1_7) des Chips `chip` (App-Thread).
    /// False, wenn es Chip oder Eingang nicht gibt.
    bool input(std::size_t chip, unsigned bit, bool& active) const noexcept {
        if (chip >= count_ || bit > 15) return false;
        active = (chips_[chip].raw.load(std::memory_order_relaxed) & (1u << bit)) == 0;
        return true;
    }

    /// IO-Thread, alle 10 ms.
    void service(std::uint32_t now_ms) noexcept {
        for (std::size_t i = 0; i < count_; ++i) {
            Chip& c = chips_[i];
            // ein fehlender oder gestoerter Chip: hoechstens alle 200 ms ein neuer Versuch
            if (!c.ready && c.attempted && now_ms - c.last_attempt_ms < retry_ms) continue;
            c.attempted = true;
            c.last_attempt_ms = now_ms;
            std::array<std::byte, 2> in{};
            ++stats_.reads;
            if (Bus::read_register(c.address, reg_input0, in) != rtos::port::stm32::I2cResult::Ok) {
                ++stats_.failures;
                if (c.ready) RTOS_LOG_WARN("PCA9555 0x%02x antwortet nicht - Eingaenge inaktiv", c.address);
                c.ready = false;
                c.raw.store(all_released, std::memory_order_relaxed);
                continue;
            }
            if (!c.ready) RTOS_LOG_INFO("PCA9555 0x%02x bereit", c.address);
            c.ready = true;
            c.raw.store(static_cast<std::uint16_t>(static_cast<unsigned>(in[0]) | static_cast<unsigned>(in[1]) << 8),
                        std::memory_order_relaxed);
        }
    }

    [[nodiscard]] const Pca9555Stats& stats() const noexcept { return stats_; }
    [[nodiscard]] bool ready(std::size_t chip) const noexcept { return chip < count_ && chips_[chip].ready; }

private:
    static constexpr std::uint32_t retry_ms = 200;

    struct Chip {
        std::uint8_t address = 0;
        bool ready = false;
        bool attempted = false;
        std::uint32_t last_attempt_ms = 0;
        std::atomic<std::uint16_t> raw{all_released};
    };

    std::array<Chip, max_chips> chips_{};
    std::size_t count_ = 0;
    Pca9555Stats stats_{};
};

}  // namespace sensact::stm32
