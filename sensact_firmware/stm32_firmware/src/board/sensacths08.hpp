// sensactHS08 ("Lochblech", Hutschiene; SNSCT_L3_TECH_HS_1 im Spitzboden), STM32F407VET6, auf rto5s.
// Belegung aus der Altfirmware, wie sie am 2017-07-30 auf die Station kam (sensact-Commit 4340689:
// SENSACTHS08 in sensactF4/.cproject, modules/bsp/sensacths/bspSTM32F4.cpp, modules/core/cBsp.h)
// und dem C#-Modell (Nodes/SensactHs08.cs). Die CubeIDE-Kopie (firmwareCubeIDE/.../compileconfig.h)
// ordnet die Station SENSACTHS07 zu (CAN2 an PB12/PB13) - das ist falsch: PB12/PB13 sind RMII TXD0/1
// des Ethernet, darum lag CAN beim HS08 auf PD0/PD1.
//
// Ein-/Ausgaenge im Hausmodell (Katalog-Board SensactHs08):
//   Bus 1 "BB" (Button-Bus): I2C3, PA8 = SCL, PC9 = SDA - die PCA9555 0x20..0x23 der Taster
//   Bus 2 "RB" (Relay-Bus):  I2C1, PB8 = SCL, PB9 = SDA - die PCA9685 0x40..0x42 (Dimmer, Relais)
//   (BB.17 = Bus 1, lokal 17 = zweiter PCA9555, IO0_1; RB.44 = dritter PCA9685, Kanal 12)
// Bus 0 (Pins des Boards) hat keine Ein-/Ausgaenge. Kein Ethernet (LAN8720 an RMII bleibt aus), kein
// MP3-Modul (UART4), kein Drehgeber.
// Die gemeinsame Board-Schnittstelle (init, Ein-/Ausgaenge, I2C-Baenke): board.hpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "rtos/port/stm32f4/bxcan.hpp"
#include "rtos/port/stm32f4/clocks.hpp"
#include "rtos/port/stm32f4/gpio.hpp"
#include "rtos/port/stm32f4/i2c.hpp"
#include "rtos/port/stm32f4/iwdg.hpp"
#include "rtos/port/stm32f4/usart.hpp"
#include "boot_protocol.hpp"
#include "rgb_leds.hpp"

#define SENSACT_CAN_RX0_HANDLER CAN1_RX0_IRQHandler
#define SENSACT_CONSOLE_HANDLER USART1_IRQHandler

namespace board {

namespace f4 = rtos::port::stm32f4;
using f4::gpio::GpioPort, f4::gpio::Pin, f4::gpio::Pull, f4::gpio::Signal, f4::gpio::Speed;

// ---- Takt: 8-MHz-Quarz (HSE_VALUE=8000000 der Altfirmware) / 4 = 2 MHz x 168 = 336 MHz VCO,
// / 2 = 168 MHz (5 Wartezyklen), / 7 = 48 MHz; APB1 42 MHz, APB2 84 MHz - wie die Altfirmware
inline constexpr f4::rcc::ClockTree clocks{.pll_source = f4::rcc::PllSource::Hse, .hse_hz = 8'000'000, .pll_m = 4,
                                           .pll_n = 168, .pll_p = 2, .pll_q = 7};
static_assert(clocks.sysclk_hz() == 168'000'000 && clocks.pclk1_hz() == 42'000'000 && clocks.pclk2_hz() == 84'000'000);
inline constexpr std::uint32_t sysclk_hz = clocks.sysclk_hz();
inline constexpr std::uint32_t fallback_hz = f4::hsi_hz;
inline constexpr std::uint16_t boot_board = sensact::boot::board_sensacths08;
inline constexpr const char* description = "sensactHS08, STM32F407";

// ---- Pins ---------------------------------------------------------------------------------------

/// Status-LED: D2 der Grundplatine ("STM32F4VE Black Board", STM32F407VET6, 8-MHz-Quarz Y2): PA6,
/// gegen 3V3, aktiv low. Die zweite LED D3 haengt an PA7 (frei: das Ethernet ist aus), die Taster
/// K0/K1 an PE4/PE3 (aktiv low), K_UP an PA0 (aktiv high). Die Altfirmware von 2017 schaltete PB7 ein
/// (ein Ueberbleibsel des HS07), die CubeIDE-Kopie PA6.
inline constexpr Pin led{GpioPort::A, 6};
inline constexpr Pin bb_scl{GpioPort::A, 8}, bb_sda{GpioPort::C, 9};  // I2C3, Button-Bus
inline constexpr Pin rb_scl{GpioPort::B, 8}, rb_sda{GpioPort::B, 9};  // I2C1, Relay-Bus

inline constexpr std::array pins{
    f4::gpio::output(led, true),  // aus
    // CAN1 -> Transceiver
    f4::gpio::alternate({GpioPort::D, 1}, Signal::CAN1_TX),
    f4::gpio::alternate({GpioPort::D, 0}, Signal::CAN1_RX, Speed::Low, Pull::Up),
    // I2C: Open-Drain mit internem Pull-up wie die Altfirmware (ob die Busse eigene haben, ist unbekannt)
    f4::gpio::alternate(bb_scl, Signal::I2C3_SCL, Speed::Low, Pull::Up, true),
    f4::gpio::alternate(bb_sda, Signal::I2C3_SDA, Speed::Low, Pull::Up, true),
    f4::gpio::alternate(rb_scl, Signal::I2C1_SCL, Speed::Low, Pull::Up, true),
    f4::gpio::alternate(rb_sda, Signal::I2C1_SDA, Speed::Low, Pull::Up, true),
    // Konsole USART1
    f4::gpio::alternate({GpioPort::A, 9}, Signal::USART1_TX),
    f4::gpio::alternate({GpioPort::A, 10}, Signal::USART1_RX, Speed::Low, Pull::Up),
};
static_assert(f4::gpio::pins_distinct(pins));

// ---- Treiber ------------------------------------------------------------------------------------

using Console = f4::BufferedUart<f4::UsartId::Usart1, {.kernel_hz = clocks.pclk2_hz(), .baud = 115'200}, 64, 1024>;
/// 50 kHz auf beiden Bussen (Altfirmware: 100 kHz): lange Kabel zu den Tastern, nur interne Pull-ups;
/// unter der 88-kHz-Grenze (ES0182 2.10.4: write_read mit Repeated Start)
using ButtonI2c = f4::I2cMaster<f4::I2cId::I2c3, {.pclk1_hz = clocks.pclk1_hz(), .cpu_hz = sysclk_hz,
                                                  .bus_hz = 50'000, .scl = bb_scl, .sda = bb_sda}>;
using RelayI2c = f4::I2cMaster<f4::I2cId::I2c1, {.pclk1_hz = clocks.pclk1_hz(), .cpu_hz = sysclk_hz,
                                                 .bus_hz = 50'000, .scl = rb_scl, .sda = rb_sda}>;
/// 125 kbit/s wie der ganze Sensact-Bus (Altfirmware: Vorteiler 21, 16 tq)
using Can = f4::BxCan<{.kernel_hz = clocks.pclk1_hz(), .cpu_hz = sysclk_hz, .bitrate = 125'000}>;
using Watchdog = f4::Iwdg<{.pclk1_hz = clocks.pclk1_hz(), .timeout_ms = 2'000}>;

/// Keine RGB-LEDs: Identify laesst die Status-LED blinken.
inline constexpr std::size_t rgb_led_count = 0;
using Indicator = sensact::stm32::NoRgbLeds;

/// Die Dimmer RB.0..8 haengen am PCA9685 0x40 auf einem Modul mit MOSFET-Stufe hinter den Ausgaengen
/// (Altlast: der MOSFET zieht den DIM-Eingang der LDD bei high auf GND) - dieser Chip wird invertiert
/// angesteuert. Wird das Modul gegen eines ohne MOSFETs getauscht (Ansteuerung wie sensactUp/LDD):
/// auf false setzen.
inline constexpr bool dimmer_module_with_mosfets = true;
inline constexpr std::uint8_t dimmer_module_address = 0x40;

}  // namespace board
