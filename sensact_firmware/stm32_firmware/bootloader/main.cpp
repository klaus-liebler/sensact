// CAN-Bootloader der CAN-Bus-Stationen, 0x0800'0000..0x0800'3FFF: sensactUp (STM32F103CB) oder
// sensactHS08 (STM32F407VE, Sektor 0) - der Chip kommt aus dem Build (CMakeLists.txt). Protokoll,
// Speicheraufteilung und Ablauf: ../boot/boot_protocol.hpp.
//
// Nach jedem Reset:
//   1. Den Wunsch der Firmware lesen und loeschen (F103 BKP_DR1, F407 Backup-SRAM): hat sie
//      "Neustart in den Bootloader" verlangt (Kommando START_IAP an die Knoten-App), wartet der
//      Bootloader 10 s, sonst 1 s.
//   2. Firmware ab 0x0800'4000 pruefen (Kopf, Vektoren, CRC32). Ohne gueltige Firmware bleibt er,
//      bis eine uebertragen ist (Status-LED 10 Hz).
//   3. Takt wie die Firmware (F103 12 MHz HSE-Bypass x 6; F407 8-MHz-Quarz, PLL 168 MHz), CAN
//      125 kbit/s, HELLO senden, auf Kommandos warten. Jedes Kommando an die Station verlaengert das
//      Fenster auf 10 s.
//   4. Firmware starten: Peripherie und Takt zurueck in den Reset-Zustand, VTOR, MSP, Sprung. Die
//      Reset-Flags in RCC_CSR bleiben stehen: die Firmware sieht, warum der Chip gestartet ist.
//      Nach einer Sitzung mit einem Sender (Update, QUERY) statt des Sprungs ein echter Reset; danach
//      wartet der Bootloader 1 s und springt (s. talked in main).
//
// Kein Kernel, keine Interrupts: alles wird abgefragt. Konsole USART1 (115200 Baud) nur zum Senden.
// Der Watchdog wird bedient, falls er laeuft (Hardware-Watchdog per Option-Byte); sonst ist das
// Schreiben in IWDG_KR wirkungslos.
#include <array>
#include <cstdint>
#include <string_view>

#include "boot_protocol.hpp"
#include "rtos/port/cortex_m/cycle_counter.hpp"
#include "rtos/port/cortex_m/registers.hpp"

#if defined(SENSACT_CHIP_STM32F407)
#include "board/sensacths08.hpp"
#include "boot_hw_f4.hpp"
#include "flash_f4.hpp"
#else
#include "board/sensactup02.hpp"
#include "boot_hw_f1.hpp"
#include "flash_f1.hpp"
#endif

namespace {

namespace boot = sensact::boot;
using rtos::port::cortex_m::CycleCounter;
using rtos::port::stm32::CanFrame;
using Can = board::Can;
using Watchdog = board::Watchdog;

#if defined(SENSACT_CHIP_STM32F407)
namespace chip = rtos::port::stm32f4;
using chip::gpio::GpioPort, chip::gpio::Signal;

/// Nur, was der Bootloader braucht: CAN, Status-LED, Konsole (TX). Alles andere bleibt im
/// Reset-Zustand (Eingang) bis die Firmware es einrichtet.
inline constexpr std::array pins{
    chip::gpio::output(board::led, true),
    chip::gpio::alternate({GpioPort::D, 1}, Signal::CAN1_TX),
    chip::gpio::alternate({GpioPort::D, 0}, Signal::CAN1_RX, chip::gpio::Speed::Low, chip::gpio::Pull::Up),
    chip::gpio::alternate({GpioPort::A, 9}, Signal::USART1_TX),
};
using Console = chip::Usart<chip::UsartId::Usart1>;
bootloader::F4Flash<Watchdog> flash;
constexpr const char* hse_name = "8 MHz crystal";

/// Takt wie die Firmware, aber ohne den ART-Cache: nur die Wartezyklen (flash_f4.hpp).
bool clocks_on() noexcept {
    const bool hse = chip::rcc::configure_clocks<board::clocks>();
    chip::flash::ACR::write(board::clocks.wait_states());
    return hse;
}

/// Peripherie, Takt und Flash-Schnittstelle wie nach dem Reset.
void reset_chip() noexcept {
    namespace g = chip::rcc::gate;
    for (const auto gate : {g::can1, g::usart1, chip::rcc::detail::ahb1(0), chip::rcc::detail::ahb1(3)}) {  // GPIOA, GPIOD
        chip::rcc::reset(gate);
        chip::rcc::disable(gate);
    }
    boot::hw::backup_access_off();
    chip::rcc::use_hsi();
    chip::rcc::CR::clear(chip::rcc::cr_pllon);
    while ((chip::rcc::CR::read() & chip::rcc::cr_pllrdy) != 0) {
    }
    chip::rcc::CR::clear(chip::rcc::cr_hseon);
    chip::rcc::CR::clear(chip::rcc::cr_hsebyp);
    chip::rcc::CFGR::write(0);
    // Wartezyklen erst nach dem Senken des Takts zuruecknehmen; Caches leeren (sie sind aus, RM0090 3.5.2)
    constexpr std::uint32_t acr_icrst = 1u << 11, acr_dcrst = 1u << 12;
    chip::flash::ACR::write(acr_icrst | acr_dcrst);
    chip::flash::ACR::write(0);
}
#else
namespace chip = rtos::port::stm32f1;
using chip::gpio::GpioPort, chip::gpio::Signal;

/// Nur, was der Bootloader braucht: CAN, Status-LED, Konsole (TX). Alles andere bleibt im
/// Reset-Zustand (Eingang, schwebend) bis die Firmware es einrichtet. Die WS2812-Versorgung (PA15,
/// SHDN) hat einen Pull-down auf der Platine und bleibt aus.
inline constexpr std::array pins{
    chip::gpio::output(board::led, true),
    chip::gpio::alternate({GpioPort::A, 12}, Signal::CAN_TX),
    chip::gpio::peripheral_input({GpioPort::A, 11}, Signal::CAN_RX, chip::gpio::Pull::Up),
    chip::gpio::alternate({GpioPort::A, 9}, Signal::USART1_TX),
};
using Console = chip::Usart<chip::UsartId::Usart1>;
bootloader::F1Flash<Watchdog> flash;
constexpr const char* hse_name = "12 MHz oscillator";

bool clocks_on() noexcept { return chip::rcc::configure_clocks<board::clocks>(); }

/// Peripherie und Takt wie nach dem Reset.
void reset_chip() noexcept {
    namespace g = chip::rcc::gate;
    for (const auto gate : {g::can1, g::usart1, g::iopa, g::iopb, g::iopc, g::iopd, g::afio}) {
        chip::rcc::reset(gate);
        chip::rcc::disable(gate);
    }
    boot::hw::backup_access_off();
    // SYSCLK zurueck auf den HSI, PLL und HSE aus, Vorteiler und Wartezyklen wie nach dem Reset
    chip::rcc::use_hsi();
    chip::rcc::CR::clear(chip::rcc::cr_pllon);
    while ((chip::rcc::CR::read() & chip::rcc::cr_pllrdy) != 0) {
    }
    chip::rcc::CR::clear(chip::rcc::cr_hseon);
    chip::rcc::CR::clear(chip::rcc::cr_hsebyp);
    chip::rcc::CFGR::write(0);
    chip::flash::set_latency(0);
}
#endif
static_assert(decltype(flash)::layout.board == board::boot_board);

// ---- Zeit: DWT-Zykluszaehler, fortlaufend aufsummiert (er laeuft nach 25..59 s ueber) ----------
std::uint32_t last_cycles = 0, spare_cycles = 0, elapsed_ms = 0;
std::uint32_t cycles_per_ms = board::sysclk_hz / 1000;

std::uint32_t now_ms() noexcept {
    const std::uint32_t c = CycleCounter::now();
    spare_cycles += c - last_cycles;
    last_cycles = c;
    elapsed_ms += spare_cycles / cycles_per_ms;
    spare_cycles %= cycles_per_ms;
    return elapsed_ms;
}

// ---- Konsole (ohne printf: der Bootloader soll klein bleiben) -----------------------------------
bool console_on = false;
void log(std::string_view s) noexcept {
    if (console_on) Console::write(s);
}
void log(unsigned v) noexcept {
    char digits[10];
    int n = 0;
    do {
        digits[n++] = static_cast<char>('0' + v % 10);
        v /= 10;
    } while (v != 0);
    while (n > 0) log(std::string_view(&digits[--n], 1));
}

bool send(const boot::Frame& f) noexcept {
    CanFrame c{.id = f.id, .extended = true, .length = f.length, .data = {}};
    for (std::size_t i = 0; i < 8; ++i) c.data[i] = f.data[i];
    const std::uint32_t start = now_ms();
    while (!Can::send(c)) {
        if (now_ms() - start > 20) return false;
    }
    return true;
}

void wait_tx_idle() noexcept {
    const std::uint32_t start = now_ms();
    while (!Can::tx_idle() && now_ms() - start < 50) {
    }
}

/// Peripherie und Takt wie nach dem Reset, dann in die Firmware.
[[noreturn]] void start_firmware() noexcept {
    log("starting firmware\n");
    if (console_on) Console::flush();
    reset_chip();

    const auto* vectors = reinterpret_cast<const std::uint32_t*>(boot::app_base);
    rtos::port::cortex_m::scb::VTOR::write(boot::app_base);
    __asm volatile(
        "dsb                \n"
        "isb                \n"
        "msr msp, %0        \n"
        "bx  %1             \n" ::"r"(vectors[0]),
        "r"(vectors[1])
        : "memory");
    __builtin_unreachable();
}

/// Nach einer Sitzung mit einem Sender: echter Reset statt Sprung (s. main). Kein Wunsch im
/// Backup-Bereich: der Bootloader wartet danach nur 1 s und startet die Firmware.
[[noreturn]] void restart_into_firmware() noexcept {
    log("restarting into the firmware\n");
    if (console_on) Console::flush();
    boot::hw::system_reset();
}

}  // namespace

// Der Bootloader hat keinen Kernel: diese Vektoren der rto5s-Tabelle braucht er nicht.
extern "C" void SVC_Handler() noexcept { boot::hw::system_reset(); }
extern "C" void PendSV_Handler() noexcept { boot::hw::system_reset(); }
extern "C" void SysTick_Handler() noexcept { boot::hw::system_reset(); }

int main() {
    const std::uint16_t request = boot::hw::take_boot_request();
    const bool stay = request == boot::bkp_stay_in_bootloader;
    CycleCounter::enable();
    const bool hse = clocks_on();
    if (!hse) cycles_per_ms = board::fallback_hz / 1000;
    last_cycles = CycleCounter::now();
    chip::gpio::configure<pins>();
    if (hse) {  // ohne HSE (Platine defekt) keine Konsole: ihr Teiler ist fuer den PLL-Takt gerechnet
        Console::configure<{.kernel_hz = board::clocks.pclk2_hz(), .baud = 115'200}>();
        console_on = true;
    }

    boot::AppHeader header{};
    const auto image = boot::check_image(flash.image(), header, decltype(flash)::layout);
    const bool app_valid = image == boot::ImageStatus::Ok;
    const std::uint8_t node =
        app_valid && header.node < boot::node_unconfigured ? static_cast<std::uint8_t>(header.node) : boot::node_unconfigured;
    header.name[sizeof header.name - 1] = '\0';
    log("\nsensact bootloader ");
    log(boot::BOOTLOADER_VERSION);
    log(" (protocol ");
    log(boot::PROTOCOL_VERSION);
    log(", ");
    log(board::description);
    log(")\n");
    if (app_valid) {
        log("firmware ");
        log(header.name);
        log(" (station ");
        log(header.node);
        log(", ");
        log(static_cast<unsigned>(header.image_size));
        log(" bytes)\n");
    } else {
        log("no valid firmware (reason ");
        log(static_cast<unsigned>(image));
        log(") - waiting for an update\n");
    }

    if (!hse || !Can::init()) {
        log(hse ? "CAN does not start\n" : hse_name);
        if (!hse) log(" does not start\n");
        if (app_valid) start_firmware();
        for (;;) {  // ohne CAN und ohne Firmware: nichts zu tun, LED schnell blinkend
            Watchdog::kick();
            chip::gpio::write(board::led, (now_ms() / 50) % 2 != 0);
        }
    }

    boot::Session session(flash, node, app_valid, header.image_crc, stay);
    (void)send(session.hello());
    std::uint32_t deadline = now_ms() + (stay ? boot::window_long_ms : boot::window_short_ms);
    log("station ");
    log(node);
    log(", waiting ");
    log(deadline - now_ms());
    log(" ms\n");

    // Hat die Station mit einem Sender gesprochen (Update, QUERY), startet die Firmware nicht per Sprung,
    // sondern ueber einen echten Reset: danach Bootloader ohne Wunsch -> 1 s -> Sprung, wie nach dem
    // Einschalten. Am sensactHS08 (F407) empfing die Firmware nach dem Sprung direkt aus einer
    // Flash-Sitzung nichts mehr (TEC 200, REC 0, Fehlerrahmen fuer alle anderen am Bus) - nach der
    // Reset-Taste lief sie einwandfrei (2026-11-29, docs/known-issues.md).
    bool talked = false;
    for (;;) {
        Watchdog::kick();
        CanFrame c;
        while (Can::receive(c)) {
            if (!c.extended) continue;
            boot::Frame in{.id = c.id, .length = c.length, .data = {}};
            for (std::size_t i = 0; i < 8; ++i) in.data[i] = c.data[i];
            if (!session.for_us(in)) continue;
            talked = true;
            deadline = now_ms() + boot::window_long_ms;
            boot::Frame reply;
            if (session.handle(in, reply)) (void)send(reply);
            if (session.start_requested()) {
                wait_tx_idle();
                restart_into_firmware();
            }
        }
        const std::uint32_t t = now_ms();
        if (session.app_valid() && static_cast<std::int32_t>(t - deadline) >= 0) {
            if (talked) restart_into_firmware();
            start_firmware();
        }
        // Status-LED (aktiv low): 2,5 Hz im Fenster, 10 Hz ohne gueltige Firmware
        chip::gpio::write(board::led, (t / (session.app_valid() ? 200 : 50)) % 2 != 0);
    }
}
