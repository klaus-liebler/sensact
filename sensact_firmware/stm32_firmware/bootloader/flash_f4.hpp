// Flash-Programmierung des STM32F407 (RM0090 Rev 22: 3.6 "Erase and program operations", 3.9.3
// FLASH_KEYR, 3.9.5 FLASH_SR, 3.9.7 FLASH_CR; Zeiten DS8626 Rev 12 Tabelle 40): sektorweise loeschen,
// Woerter schreiben (PSIZE x32: 2,7..3,6 V, RM0090 Tabelle 13). Nur der Bootloader schreibt den Flash.
//
// Waehrend eines Loesch- oder Schreibvorgangs haelt jeder Lesezugriff auf den Flash die CPU an (der
// F407 hat keinen zweiten Bank) - ein 128-KB-Sektor braucht bis zu 2 s. Die Warteschleife laeuft
// darum aus dem RAM (wait_from_ram) und bedient dabei den Watchdog: laeuft er (Hardware-Watchdog per
// Option-Byte, ~0,35..1 s nach dem Reset), wuerde er sonst mitten im Loeschen zuschlagen.
// Der ART-Cache (FLASH_ACR ICEN/DCEN) bleibt im Bootloader aus (main.cpp): nach dem Loeschen koennten
// sonst alte Zeilen im Cache stehen (RM0090 3.6.4 "Programming and caches").
#pragma once

#include <cstdint>

#include "boot_protocol.hpp"
#include "rtos/port/stm32f4/chip.hpp"

namespace bootloader {

namespace f4 = rtos::port::stm32f4;

namespace f4_flash_detail {
inline constexpr std::uintptr_t flash_sr = 0x4002'3C0C, iwdg_kr = 0x4000'3000;
inline constexpr std::uint32_t sr_bsy = 1u << 16;

/// Bis der Flash fertig ist, aus dem RAM (Abschnitt .data: der Start kopiert ihn mit den Daten) - und
/// nur mit Registerzugriffen, ohne einen Aufruf in den Flash.
[[gnu::section(".data.sensact_ramfunc"), gnu::noinline, gnu::long_call]] inline void wait_from_ram() noexcept {
    auto* sr = reinterpret_cast<volatile std::uint32_t*>(flash_sr);
    auto* kr = reinterpret_cast<volatile std::uint32_t*>(iwdg_kr);
    while ((*sr & sr_bsy) != 0) {
        *kr = 0xAAAAu;  // IWDG nachladen (wirkungslos, wenn er nicht laeuft)
    }
}
}  // namespace f4_flash_detail

template <class Watchdog>
class F4Flash {
public:
    static constexpr const sensact::boot::Layout& layout = sensact::boot::layout_sensacths08;
    static constexpr std::uint32_t program_unit = 4;  // Woerter (PSIZE x32)
    static constexpr unsigned first_app_sector = 1;   // Sektor 0 ist der Bootloader
    static_assert(f4::flash_sector_start(first_app_sector) == sensact::boot::app_base);
    static_assert(f4::flash_sector_start(f4::flash_sector_count - 1) + f4::flash_sector_bytes(f4::flash_sector_count - 1) ==
                  sensact::boot::flash_base + layout.flash_size);

    /// Ab app_base die Sektoren fuer `size` Byte loeschen (je 250..2000 ms) und pruefen; units: wie viele.
    bool erase(std::uint32_t size, std::uint32_t& units) noexcept {
        units = 0;
        for (unsigned s = first_app_sector; s < f4::flash_sector_count; ++s) {
            if (f4::flash_sector_start(s) >= sensact::boot::app_base + size) break;
            if (!erase_sector(s)) return false;
            ++units;
        }
        return f4::flash_sector_start(first_app_sector + units) >= sensact::boot::app_base + size ||
               first_app_sector + units == f4::flash_sector_count;
    }

    /// n Bytes (Vielfaches von 4) ab address (wortausgerichtet) schreiben und pruefen.
    bool program(std::uint32_t address, const std::uint8_t* data, std::uint32_t n) noexcept {
        if ((address & 3u) != 0 || (n & 3u) != 0 || address < sensact::boot::app_base ||
            address + n > sensact::boot::flash_base + layout.flash_size) {
            return false;
        }
        Watchdog::kick();
        unlock();
        CR::write(cr_psize_x32 | cr_pg);
        bool ok = true;
        for (std::uint32_t i = 0; i < n && ok; i += 4) {
            auto* cell = reinterpret_cast<volatile std::uint32_t*>(address + i);
            const std::uint32_t v = data[i] | (std::uint32_t{data[i + 1]} << 8) | (std::uint32_t{data[i + 2]} << 16) |
                                    (std::uint32_t{data[i + 3]} << 24);
            *cell = v;
            ok = wait_done() && *cell == v;
        }
        CR::write(cr_psize_x32);
        lock();
        return ok;
    }

    [[nodiscard]] const std::uint8_t* image() const noexcept {
        return reinterpret_cast<const std::uint8_t*>(sensact::boot::app_base);
    }

private:
    using KEYR = f4::PReg<0x0002'3C00 + 0x04>;
    using SR = f4::PReg<0x0002'3C00 + 0x0C>;
    using CR = f4::PReg<0x0002'3C00 + 0x10>;
    static_assert(f4::periph_base + 0x0002'3C0C == f4_flash_detail::flash_sr);
    static constexpr std::uint32_t sr_eop = 1u << 0, sr_operr = 1u << 1, sr_wrperr = 1u << 4, sr_pgaerr = 1u << 5,
                                   sr_pgperr = 1u << 6, sr_pgserr = 1u << 7;
    static constexpr std::uint32_t sr_errors = sr_operr | sr_wrperr | sr_pgaerr | sr_pgperr | sr_pgserr;
    static constexpr std::uint32_t cr_pg = 1u << 0, cr_ser = 1u << 1, cr_snb_pos = 3, cr_psize_x32 = 2u << 8,
                                   cr_strt = 1u << 16, cr_lock = 1u << 31;

    bool erase_sector(unsigned sector) noexcept {
        Watchdog::kick();
        unlock();
        CR::write(cr_psize_x32 | cr_ser | (sector << cr_snb_pos));
        CR::write(cr_psize_x32 | cr_ser | (sector << cr_snb_pos) | cr_strt);
        const bool ok = wait_done();
        CR::write(cr_psize_x32);
        lock();
        Watchdog::kick();
        if (!ok) return false;
        const auto* p = reinterpret_cast<const volatile std::uint32_t*>(f4::flash_sector_start(sector));
        for (std::uint32_t i = 0; i < f4::flash_sector_bytes(sector) / 4; ++i) {
            if (p[i] != 0xFFFF'FFFFu) return false;
        }
        return true;
    }

    static void unlock() noexcept {
        f4_flash_detail::wait_from_ram();
        if ((CR::read() & cr_lock) != 0) {
            KEYR::write(0x4567'0123u);
            KEYR::write(0xCDEF'89ABu);
        }
        SR::write(sr_eop | sr_errors);  // Flags loeschen (1 schreiben)
    }
    static void lock() noexcept { CR::write(CR::read() | cr_lock); }

    /// Ende des Vorgangs; false bei einem Fehlerflag (Schreibschutz, Ausrichtung, Parallelitaet, Ablauf).
    static bool wait_done() noexcept {
        f4_flash_detail::wait_from_ram();
        const std::uint32_t sr = SR::read();
        SR::write(sr_eop | sr_errors);
        return (sr & sr_errors) == 0;
    }
};

}  // namespace bootloader
