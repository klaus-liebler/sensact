#include <rtos/log/log.hpp>

#include "board/board.hpp"
#include "firmware.hpp"
#include "pca9685_bank.hpp"
#include "rotary_detent.hpp"

namespace board {

Console console;
Indicator indicator;
std::array<std::uint32_t, rgb_led_count> rgb_frame{};

namespace {

/// Bus 0: die Pins des Boards; Bus 1 ("BB", Stecker P11): die PCA9685 der Station.
constexpr unsigned bus_internal = 0, bus_i2c = 1;
sensact::stm32::Pca9685Bank<I2c, firmware::Kernel::Lock> pca;

std::array<std::uint16_t, rtos::devices::ws2812_slots(rgb_led_count)> rgb_slots{};

/// Drehgeber: Rastungen aus dem Zaehler mit Hysterese (rotary_detent.hpp; Quadratur x4, 4 Schritte je
/// Rastung). Frueher Encoder-Modus TI1 und Zaehler / 2 abgerundet: an langen Leitungen (L3_WORK) kamen
/// Stoerschritte als Rastung in der falschen Richtung an.
sensact::stm32::RotaryDetent rotary[2];

template <class Tim>
void start_encoder() noexcept {
    Tim::init();
    // Quadratur auf beiden Spuren (x4): ein Stoerimpuls auf einer Spur zaehlt +1 und gleich wieder -1.
    // TI1 invertiert (Drehrichtung wie bisher), Filter 15 (staerkstes Eingangsfilter)
    Tim::template configure_encoder<f1::EncoderMode::Both, 15, true>();
    Tim::start();
}

const Output* find_output(std::uint16_t index) noexcept {
    for (const Output& o : outputs) {
        if (io_index(o.pin) == index) return &o;
    }
    return nullptr;
}

}  // namespace

bool init() noexcept {
    const bool hse = f1::rcc::configure_clocks<clocks>();
    f1::gpio::configure<pins>();
    rtos::port::cortex_m::CycleCounter::enable();
    console.start();

    Pwm::init();
    Pwm::configure_pwm<1>();
    Pwm::configure_pwm<2>();
    Pwm::configure_pwm<3>();
    Pwm::configure_pwm<4>();
    Pwm::start();

    start_encoder<Rotary1>();
    start_encoder<Rotary2>();
    rotary[0].reset(static_cast<std::uint16_t>(Rotary1::counter()));
    rotary[1].reset(static_cast<std::uint16_t>(Rotary2::counter()));

    // WS2812: TIM1 laeuft dauernd mit 800 kHz, CCR1 = 0 (Leitung low), DMA erst mit show_rgb()
    LedTimer::init();
    LedTimer::configure_pwm<1>();
    LedTimer::set_compare<1>(0);
    LedDma::init();
    LedTimer::enable_update_dma();
    LedTimer::start();

    I2c::init();
    return hse;
}

std::uint32_t take_reset_flags(bool& watchdog) noexcept {
    const std::uint32_t flags = f1::rcc::take_reset_flags();
    watchdog = (flags & f1::rcc::csr_iwdgrstf) != 0;
    return flags;
}

void set_led(bool on) noexcept { f1::gpio::write(led, !on); }

void set_led_supply(bool on) noexcept { f1::gpio::write(supply_5v, on); }

bool show_rgb(const std::array<std::uint32_t, rgb_led_count>& frame) noexcept {
    if (LedDma::busy()) return false;
    rtos::devices::ws2812_encode(frame, rgb_slots, ws2812_timing);
    if (!LedDma::start(LedTimer::compare_address<1>(), rgb_slots.data(), rgb_slots.size())) return false;
    rgb_frame = frame;
    return true;
}

bool read_input(std::uint16_t id, bool& active) noexcept {
    if ((id >> 14) != bus_internal) return false;
    const std::uint16_t index = id & 0x3FFFu;
    for (const Input& i : inputs) {
        if (io_index(i.pin) == index) {
            active = !f1::gpio::read(i.pin);  // aktiv low
            return true;
        }
    }
    return false;
}

bool write_output(std::uint16_t id, std::uint16_t value) noexcept {
    const unsigned bus = id >> 14, local = id & 0x3FFFu;
    if (bus == bus_i2c) return pca.set(local >> 4, local & 0xFu, value);
    if (bus != bus_internal) return false;
    const Output* o = find_output(static_cast<std::uint16_t>(local));
    if (o == nullptr) return false;
    switch (o->kind) {
        case OutKind::Pwm:
            switch (o->channel) {
                case 1: Pwm::set_compare<1>(value); break;
                case 2: Pwm::set_compare<2>(value); break;
                case 3: Pwm::set_compare<3>(value); break;
                case 4: Pwm::set_compare<4>(value); break;
                default: return false;
            }
            return true;
        case OutKind::Digital: f1::gpio::write(o->pin, value != 0); return true;
        case OutKind::DigitalInv: f1::gpio::write(o->pin, value == 0); return true;
    }
    return false;
}

void read_rotary(unsigned encoder, std::uint16_t& detents, bool& pressed) noexcept {
    if (encoder > 1) {
        detents = 0;
        pressed = false;
        return;
    }
    const auto cnt = static_cast<std::uint16_t>(encoder == 0 ? Rotary1::counter() : Rotary2::counter());
    detents = static_cast<std::uint16_t>(rotary[encoder].update(cnt));
    pressed = !f1::gpio::read(encoder == 0 ? rot1_push : rot2_push);
}

AddChip add_pca9555(unsigned bus, std::uint8_t) noexcept {
    return bus == bus_i2c ? AddChip::Unsupported : AddChip::NoSuchBus;
}

AddChip add_pca9685(unsigned bus, std::uint8_t address) noexcept {
    if (bus != bus_i2c) return AddChip::NoSuchBus;
    return pca.add(address) ? AddChip::Ok : AddChip::Full;
}

void io_start() noexcept { pca.start(); }

void io_service(std::uint32_t now_ms) noexcept { pca.service(now_ms); }

bool io_fault() noexcept {
    for (std::size_t i = 0; i < pca.count(); ++i) {
        if (!pca.ready(i)) return true;
    }
    return false;
}

void log_io_diagnostics() noexcept {
    const auto& i2c = I2c::stats();
    const auto& p = pca.stats();
    RTOS_LOG_INFO("I2C nack=%lu err=%lu recover=%lu/%lu PCA transfers=%lu failures=%lu reinits=%lu ready=%u%u",
                  (unsigned long)i2c.nacks, (unsigned long)i2c.errors, (unsigned long)i2c.recoveries,
                  (unsigned long)i2c.failed_recoveries, (unsigned long)p.transfers, (unsigned long)p.failures,
                  (unsigned long)p.reinits, pca.ready(0) ? 1u : 0u, pca.ready(1) ? 1u : 0u);
}

}  // namespace board
