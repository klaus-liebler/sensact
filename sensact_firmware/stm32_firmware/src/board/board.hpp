#pragma once
// Was die Firmware (main.cpp, log.cpp) von einem Board braucht - fuer jedes Board gleich. Welches
// Board, waehlt der Build (SENSACT_BOARD in CMakeLists.txt -> SENSACT_BOARD_HEADER):
//   board/sensactup02.hpp  sensactUp Rev 0.2, STM32F103CBT6 (Unterputz)
//   board/sensacths08.hpp  sensactHS08, STM32F407VET6 (Hutschiene)
// Der Board-Header liefert Takt und Treiber-Typen:
//   clocks, sysclk_hz, fallback_hz (Takt ohne HSE), boot_board (boot_protocol.hpp), description,
//   Console, Can, Watchdog, Indicator (RgbLeds oder NoRgbLeds), rgb_led_count,
//   SENSACT_CAN_RX0_HANDLER / SENSACT_CONSOLE_HANDLER (Namen der Interrupt-Handler).
//
// Ein-/Ausgaenge heissen wie im Hausmodell (InOutId): Bus = id >> 14, lokaler Index = id & 0x3FFF;
// an einem I2C-Bus Chip = lokal >> 4 (Reihenfolge der Anmeldung), Kanal = lokal & 0xF.
#include <cstdint>

#include SENSACT_BOARD_HEADER

namespace board {

extern Console console;
extern Indicator indicator;

/// Takt, Pins, Treiber. False: der Quarz/Oszillator (HSE) laeuft nicht (der Knoten bleibt dann auf
/// dem HSI und ohne CAN - das Board ist defekt).
[[nodiscard]] bool init() noexcept;

/// RCC_CSR-Reset-Flags lesen und loeschen; watchdog: der IWDG hat zurueckgesetzt.
[[nodiscard]] std::uint32_t take_reset_flags(bool& watchdog) noexcept;

void set_led(bool on) noexcept;

/// Eingang (App-Thread); false, wenn es ihn auf dieser Station nicht gibt.
bool read_input(std::uint16_t id, bool& active) noexcept;
/// Ausgang (App-Thread): 0 aus, 0xFFFF voll an, dazwischen PWM; false, wenn es ihn nicht gibt.
bool write_output(std::uint16_t id, std::uint16_t value) noexcept;

/// Drehgeber 0/1: Rastungen (modulo 2^16) und Taster; ohne Drehgeber 0 und nicht gedrueckt.
void read_rotary(unsigned encoder, std::uint16_t& detents, bool& pressed) noexcept;

// ---- Erweiterungs-Chips an den I2C-Bussen (aus der Stationskonfiguration) ----------------------
enum class AddChip : std::uint8_t {
    Ok,
    NoSuchBus,    ///< die Station hat keinen I2C-Bus mit diesem Index
    Unsupported,  ///< der Bus kann diesen Chip-Typ nicht (z. B. PCA9555 am sensactUp)
    Full,         ///< zu viele Chips am Bus
};
/// Vor io_start(), aus dem App-Thread. Reihenfolge je Bus und Typ = Chip-Index im Hausmodell.
AddChip add_pca9555(unsigned bus, std::uint8_t address) noexcept;
AddChip add_pca9685(unsigned bus, std::uint8_t address) noexcept;

/// IO-Thread: einmal io_start(), dann alle 10 ms io_service().
void io_start() noexcept;
void io_service(std::uint32_t now_ms) noexcept;
/// Ein angemeldeter Chip antwortet nicht (Status-LED, Fehleranzeige).
[[nodiscard]] bool io_fault() noexcept;
void log_io_diagnostics() noexcept;

}  // namespace board
