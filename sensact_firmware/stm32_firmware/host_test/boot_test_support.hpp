// Gemeinsam fuer die Host-Tests des Bootloader-Protokolls (test_boot_protocol.cpp) und des
// Sende-Automaten (test_boot_sender.cpp): Flashs wie die des F103 und des F407 und versiegelte
// Test-Images.
#pragma once

#include <cstdint>
#include <cstring>
#include <random>
#include <vector>

#include "boot_protocol.hpp"

namespace sensact::boot::test {

/// Halbwort nur auf geloeschte Zellen, Loeschen seitenweise (wie der F103).
class FakeFlash {
public:
    static constexpr const Layout& layout = layout_sensactup02;
    static constexpr std::uint32_t program_unit = 2;

    FakeFlash() : mem(app_max_size, 0x00) {}  // nicht geloescht: Schreiben ohne Loeschen faellt auf

    bool erase(std::uint32_t size, std::uint32_t& units) {
        units = (size + page_size - 1) / page_size;
        for (std::uint32_t p = 0; p < units; ++p) {
            if (!erase_page(app_base + p * page_size)) return false;
        }
        return true;
    }

    bool erase_page(std::uint32_t address) {
        if (address < app_base || (address - app_base) % page_size != 0 || address - app_base >= app_max_size) return false;
        std::memset(&mem[address - app_base], 0xFF, page_size);
        ++erases;
        return !fail_erase;
    }
    bool program(std::uint32_t address, const std::uint8_t* p, std::uint32_t n) {
        if ((address & 1u) != 0 || (n & 1u) != 0 || address < app_base || address - app_base + n > app_max_size) return false;
        for (std::uint32_t i = 0; i < n; i += 2) {
            std::uint8_t* cell = &mem[address - app_base + i];
            if (cell[0] != 0xFF || cell[1] != 0xFF) return false;  // F1: PGERR, Halbwort nicht geloescht
            cell[0] = p[i];
            cell[1] = p[i + 1];
        }
        ++programs;
        return !fail_program;
    }
    const std::uint8_t* image() { return mem.data(); }

    std::vector<std::uint8_t> mem;
    int erases = 0, programs = 0;
    bool fail_erase = false, fail_program = false;
};

/// Wort nur auf geloeschte Zellen, Loeschen sektorweise (wie der F407: Sektoren 1..7 ab app_base,
/// 3 x 16 KB, 64 KB, 3 x 128 KB - RM0090 Tabelle 5).
class FakeFlashF4 {
public:
    static constexpr const Layout& layout = layout_sensacths08;
    static constexpr std::uint32_t program_unit = 4;
    static constexpr std::uint32_t sectors[] = {16 * 1024, 16 * 1024, 16 * 1024, 64 * 1024,
                                                128 * 1024, 128 * 1024, 128 * 1024};

    FakeFlashF4() : mem(layout.app_max_size(), 0x00) {}

    bool erase(std::uint32_t size, std::uint32_t& units) {
        units = 0;
        std::uint32_t at = 0;
        for (std::uint32_t s : sectors) {
            if (at >= size) break;
            std::memset(&mem[at], 0xFF, s);
            at += s;
            ++units;
            ++erases;
        }
        return !fail_erase && at >= size;
    }
    bool program(std::uint32_t address, const std::uint8_t* p, std::uint32_t n) {
        if ((address & 3u) != 0 || (n & 3u) != 0 || address < app_base || address - app_base + n > mem.size()) return false;
        for (std::uint32_t i = 0; i < n; ++i) {
            if (mem[address - app_base + i] != 0xFF) return false;  // nur geloeschte Zellen (PGSERR/PGPERR sonst)
            mem[address - app_base + i] = p[i];
        }
        ++programs;
        return !fail_program;
    }
    const std::uint8_t* image() { return mem.data(); }

    std::vector<std::uint8_t> mem;
    int erases = 0, programs = 0;
    bool fail_erase = false, fail_program = false;
};

/// Ein versiegeltes Image (gueltiger Kopf, Vektoren, CRC) mit Zufallsinhalt, fuer das Board von `layout`.
inline std::vector<std::uint8_t> make_image(std::uint32_t size, std::uint16_t node, std::uint32_t seed = 1,
                                            const Layout& layout = layout_sensactup02) {
    std::vector<std::uint8_t> img(size);
    std::mt19937 rng(seed);
    for (auto& b : img) b = static_cast<std::uint8_t>(rng());
    auto put32 = [&](std::uint32_t at, std::uint32_t v) {
        for (int i = 0; i < 4; ++i) img[at + i] = static_cast<std::uint8_t>(v >> (8 * i));
    };
    put32(0, layout.ram_base + layout.ram_size);    // MSP
    put32(4, app_base + layout.header_offset + 0x101);  // Reset_Handler (Thumb), hinter dem Kopf
    AppHeader h{};
    h.magic = app_magic;
    h.version = header_version;
    h.board = layout.board;
    h.node = node;
    h.image_size = size;
    h.image_crc = 0;
    h.build_time = 1'764'000'000;
    std::strncpy(h.name, "SNSCT_L1_LVNG_UP", sizeof h.name);
    std::memcpy(&img[layout.header_offset], &h, sizeof h);
    const std::uint32_t crc = image_crc(img.data(), size, layout.crc_offset());
    put32(layout.crc_offset(), crc);
    return img;
}

}  // namespace sensact::boot::test
