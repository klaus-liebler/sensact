// Was Bootloader und Firmware am STM32F407 gemeinsam brauchen: ein Wort im Backup-SRAM (Wunsch "im
// Bootloader bleiben" ueber einen Reset hinweg) und den Software-Reset. RM0090 Rev 22: 2.3 Memory map
// (BKPSRAM 0x4002'4000), 5.1.2 Battery backup domain (Backup domain access: PWREN, DBP, BKPSRAMEN), 5.4.1 PWR_CR (DBP,
// Bit 8), 7.3.10 RCC_AHB1ENR (BKPSRAMEN, Bit 18), 7.3.13 RCC_APB1ENR (PWREN, Bit 28); ARMv7-M
// AIRCR.SYSRESETREQ.
//
// Nicht die RTC-Backup-Register wie BKP_DR1 am F103: RM0090 verlangt fuer ihren Zugriff einen
// gewaehlten und eingeschalteten RTC-Takt (RCC_BDCR RTCSEL/RTCEN), und RTCSEL laesst sich nur einmal
// je Backup-Domain-Reset setzen. Das Backup-SRAM braucht nur seinen Takt und DBP. Es bleibt bei jedem
// System-Reset (Watchdog, SYSRESETREQ, NRST) stehen; nach dem Einschalten ist es zufaellig (anders
// als BKP_DR1, das dann 0 ist) - darum ein 32-bit-Muster: ein zufaelliger Treffer verlaengert nur das
// Fenster des Bootloaders einmal auf 10 s.
#pragma once

#include <cstdint>

#include "boot_protocol.hpp"
#include "rtos/port/cortex_m/registers.hpp"
#include "rtos/port/stm32f4/chip.hpp"
#include "rtos/port/stm32f4/rcc.hpp"

namespace sensact::boot::hw {

namespace f4 = rtos::port::stm32f4;
namespace scb = rtos::port::cortex_m::scb;

using PWR_CR = f4::PReg<0x0000'7000 + 0x00>;
inline constexpr std::uint32_t pwr_cr_dbp = 1u << 8;
inline volatile std::uint32_t& boot_word() noexcept {
    return *reinterpret_cast<volatile std::uint32_t*>(std::uintptr_t{0x4002'4000});
}
/// Inhalt von boot_word(), wenn die Firmware in den Bootloader will.
inline constexpr std::uint32_t stay_pattern = 0x5EB0'0000u | bkp_stay_in_bootloader;

/// Takt fuer PWR und Backup-SRAM, Schreibschutz der Backup-Domaene aus (DBP).
inline void backup_access_on() noexcept {
    f4::rcc::enable(f4::rcc::gate::pwr);
    PWR_CR::set(pwr_cr_dbp);
    f4::rcc::enable(f4::rcc::gate::bkpsram);
}

/// Wieder wie nach dem Reset (vor dem Sprung in die Firmware).
inline void backup_access_off() noexcept {
    f4::rcc::disable(f4::rcc::gate::bkpsram);
    PWR_CR::clear(pwr_cr_dbp);
    f4::rcc::disable(f4::rcc::gate::pwr);
}

/// Wunsch lesen und loeschen (Bootloader): bkp_stay_in_bootloader oder 0. Der Zugriff bleibt an.
[[nodiscard]] inline std::uint16_t take_boot_request() noexcept {
    backup_access_on();
    const bool stay = boot_word() == stay_pattern;
    boot_word() = 0;
    return stay ? bkp_stay_in_bootloader : 0;
}

/// System-Reset (alle Peripherie zurueck, das Backup-SRAM bleibt).
[[noreturn]] inline void system_reset() noexcept {
    __asm volatile("dsb" ::: "memory");
    scb::AIRCR::write(scb::aircr_vectkey | (scb::AIRCR::read() & scb::aircr_prigroup_mask) | scb::aircr_sysresetreq);
    __asm volatile("dsb" ::: "memory");
    for (;;) {
    }
}

/// Neustart (Firmware): mit `to_bootloader` wartet der Bootloader danach 10 s statt 1 s auf ein Update.
[[noreturn]] inline void restart(bool to_bootloader) noexcept {
    backup_access_on();
    boot_word() = to_bootloader ? stay_pattern : 0u;
    __asm volatile("dsb" ::: "memory");  // das Wort steht im SRAM, bevor der Reset kommt
    system_reset();
}

}  // namespace sensact::boot::hw
