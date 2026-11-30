#include "board/sensacths08.hpp"

#include <rtos/log/log.hpp>

#include "board/board.hpp"
#include "firmware.hpp"
#include "pca9555_bank.hpp"
#include "pca9685_bank.hpp"

namespace board {

Console console;
Indicator indicator;

namespace {

using Lock = firmware::Kernel::Lock;

/// Ein I2C-Bus der Station mit seinen Erweiterungs-Chips (Eingaenge PCA9555, Ausgaenge PCA9685).
template <class I2c>
struct ExpansionBus {
    const char* name;
    sensact::stm32::Pca9555Bank<I2c> inputs{};
    sensact::stm32::Pca9685Bank<I2c, Lock> outputs{};

    void log() const noexcept {
        const auto& i2c = I2c::stats();
        const auto& in = inputs.stats();
        const auto& out = outputs.stats();
        unsigned in_ready = 0, out_ready = 0;
        for (std::size_t i = 0; i < inputs.count(); ++i) in_ready += inputs.ready(i) ? 1u : 0u;
        for (std::size_t i = 0; i < outputs.count(); ++i) out_ready += outputs.ready(i) ? 1u : 0u;
        RTOS_LOG_INFO("%s nack=%lu err=%lu recover=%lu/%lu PCA9555 %u/%u reads=%lu failures=%lu "
                      "PCA9685 %u/%u transfers=%lu failures=%lu reinits=%lu",
                      name, (unsigned long)i2c.nacks, (unsigned long)i2c.errors, (unsigned long)i2c.recoveries,
                      (unsigned long)i2c.failed_recoveries, in_ready, (unsigned)inputs.count(),
                      (unsigned long)in.reads, (unsigned long)in.failures, out_ready, (unsigned)outputs.count(),
                      (unsigned long)out.transfers, (unsigned long)out.failures, (unsigned long)out.reinits);
    }
    [[nodiscard]] bool fault() const noexcept {
        for (std::size_t i = 0; i < inputs.count(); ++i) {
            if (!inputs.ready(i)) return true;
        }
        for (std::size_t i = 0; i < outputs.count(); ++i) {
            if (!outputs.ready(i)) return true;
        }
        return false;
    }
};

constexpr unsigned bus_bb = 1, bus_rb = 2;
ExpansionBus<ButtonI2c> bb{.name = "BB"};
ExpansionBus<RelayI2c> rb{.name = "RB"};
std::uint32_t last_input_poll_ms = 0;

/// PCA9555 alle 20 ms (der App-Takt): 4 Chips brauchen bei 50 kHz ~3,6 ms Bus, und der Treiber wartet aktiv.
constexpr std::uint32_t input_poll_ms = 20;

}  // namespace

bool init() noexcept {
    const bool hse = f4::rcc::configure_clocks<clocks>();
    f4::gpio::configure<pins>();
    rtos::port::cortex_m::CycleCounter::enable();
    console.start();
    ButtonI2c::init();
    RelayI2c::init();
    return hse;
}

std::uint32_t take_reset_flags(bool& watchdog) noexcept {
    const std::uint32_t flags = f4::rcc::take_reset_flags();
    watchdog = (flags & f4::rcc::csr_iwdgrstf) != 0;
    return flags;
}

void set_led(bool on) noexcept { f4::gpio::write(led, !on); }

bool read_input(std::uint16_t id, bool& active) noexcept {
    const unsigned local = id & 0x3FFFu;
    switch (id >> 14) {
        case bus_bb: return bb.inputs.input(local >> 4, local & 0xFu, active);
        case bus_rb: return rb.inputs.input(local >> 4, local & 0xFu, active);
        default: return false;
    }
}

bool write_output(std::uint16_t id, std::uint16_t value) noexcept {
    const unsigned local = id & 0x3FFFu;
    switch (id >> 14) {
        case bus_bb: return bb.outputs.set(local >> 4, local & 0xFu, value);
        case bus_rb: return rb.outputs.set(local >> 4, local & 0xFu, value);
        default: return false;
    }
}

void read_rotary(unsigned, std::uint16_t& detents, bool& pressed) noexcept {
    detents = 0;
    pressed = false;
}

AddChip add_pca9555(unsigned bus, std::uint8_t address) noexcept {
    switch (bus) {
        case bus_bb: return bb.inputs.add(address) ? AddChip::Ok : AddChip::Full;
        case bus_rb: return rb.inputs.add(address) ? AddChip::Ok : AddChip::Full;
        default: return AddChip::NoSuchBus;
    }
}

AddChip add_pca9685(unsigned bus, std::uint8_t address) noexcept {
    const bool invert = dimmer_module_with_mosfets && bus == bus_rb && address == dimmer_module_address;
    if (invert) RTOS_LOG_WARN("PCA9685 0x%02X: module with MOSFET stage - outputs inverted", address);
    switch (bus) {
        case bus_bb: return bb.outputs.add(address) ? AddChip::Ok : AddChip::Full;
        case bus_rb: return rb.outputs.add(address, invert) ? AddChip::Ok : AddChip::Full;
        default: return AddChip::NoSuchBus;
    }
}

void io_start() noexcept {
    if (bb.outputs.count() != 0) bb.outputs.start();
    if (rb.outputs.count() != 0) rb.outputs.start();
}

void io_service(std::uint32_t now_ms) noexcept {
    if (now_ms - last_input_poll_ms >= input_poll_ms) {
        last_input_poll_ms = now_ms;
        bb.inputs.service(now_ms);
        rb.inputs.service(now_ms);
    }
    bb.outputs.service(now_ms);
    rb.outputs.service(now_ms);
}

bool io_fault() noexcept { return bb.fault() || rb.fault(); }

void log_io_diagnostics() noexcept {
    bb.log();
    rb.log();
}

}  // namespace board
