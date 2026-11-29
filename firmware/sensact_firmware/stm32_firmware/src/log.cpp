// Log der Station (RTOS_LOG_*, rtos/log/log.hpp - Apps, Middleware und Firmware) auf die Konsole
// USART1 (Stecker P4, 115200 Baud), im Format und mit den Farben von rtoos (rtos::log::format_line):
//
//     4711 INF blind.cc:123: J1 up {CUR:40, TAR:100}
//
// Ohne Journal: 20 KB RAM reichen nicht fuer einen Ring, den spaeter jemand liest. Jede Zeile geht
// sofort in den Sendepuffer der Konsole (512 Byte, leert sich mit ~11 Byte/ms):
// - Eine Zeile (ein Block) geht ganz hinein oder gar nicht - nie halb, sonst haengt die naechste
//   Zeile an einem Bruchstueck. Verworfene Zeilen werden gezaehlt und vor der naechsten Zeile, die
//   wieder passt, gemeldet ("... 31 lines lost").
// - Normalerweise wartet das Log nie. Nur waehrend log_wait_for_console(true) (Anlauf: die Apps
//   melden sich in wenigen ms mit ~2,5 KB) wartet ein Thread auf Platz - je Zeile hoechstens
//   max_wait_line_ms, insgesamt hoechstens max_wait_total_ms (der Watchdog wird in der Zeit nicht
//   bedient); danach wird wieder verworfen.
// Formatiert wird nur der Praefix in einen kleinen Puffer, der Text folgt direkt - so bleibt der
// Stack des loggenden Threads klein (rtoos haelt den Text schon mit 160 Byte auf dem Stack). Zwei
// Threads loggen: alles, was zu einer Zeile gehoert, kommt unter einer Kernel-Sperre in den Puffer.
#include "log.hpp"

#include <array>
#include <atomic>
#include <cstdio>
#include <span>
#include <string_view>

#include <rtos/log/log.hpp>

#include "board/sensactup02.hpp"
#include "firmware.hpp"

namespace {

#ifndef SENSACT_LOG_COLORS
#define SENSACT_LOG_COLORS 1
#endif
constexpr bool colour = SENSACT_LOG_COLORS != 0;

// dieselben Farben wie rtos::log::format_line
constexpr std::array<const char*, 6> colours{"\x1b[94m", "\x1b[36m", "\x1b[32m", "\x1b[33m", "\x1b[31m", "\x1b[35m"};
constexpr std::string_view indent{"                         "};  // Folgezeilen eines Blocks
static_assert(indent.size() == rtos::log::prefix_width);
constexpr std::string_view crlf{"\r\n"};

constexpr std::uint32_t max_wait_line_ms = 50;
constexpr std::uint32_t max_wait_total_ms = 1'000;

std::atomic<bool> wait_enabled{false};
std::uint32_t waited_ms = 0;  // nur unter der Sperre bzw. vom wartenden Thread
std::uint32_t lost = 0;       // unter der Sperre

void write(std::string_view s) noexcept { (void)board::console.write(std::as_bytes(std::span(s.data(), s.size()))); }

// Zeilen und Bytes eines Eintrags (Folgezeilen eingerueckt, jede mit CR LF)
struct Size {
    std::size_t lines = 0, bytes = 0;
};
Size size_of(std::size_t head, std::string_view lines) noexcept {
    Size s;
    for (bool first = true;; first = false) {
        const std::size_t end = std::min(lines.find('\n'), lines.size());
        ++s.lines;
        s.bytes += (first ? head : indent.size()) + end + crlf.size();
        if (end == lines.size()) return s;
        lines.remove_prefix(end + 1);
    }
}

// Unter der Sperre: Verlustmeldung (falls noetig) und Eintrag, wenn beides ganz passt
bool try_write(std::string_view head, std::string_view lines, std::size_t bytes) noexcept {
    std::array<char, 48> note;
    std::size_t note_len = 0;
    if (lost != 0) {
        const int n = std::snprintf(note.data(), note.size(),
                                    colour ? "\x1b[90m... %lu lines lost\x1b[0m\r\n" : "... %lu lines lost\r\n",
                                    static_cast<unsigned long>(lost));
        note_len = n < 0 ? 0 : std::min<std::size_t>(static_cast<std::size_t>(n), note.size() - 1);
    }
    if (board::console.tx_space() < note_len + bytes) return false;
    if (note_len != 0) {
        write({note.data(), note_len});
        lost = 0;
    }
    for (bool first = true;; first = false) {
        const std::size_t end = std::min(lines.find('\n'), lines.size());
        write(first ? head : indent);
        write(lines.substr(0, end));
        write(crlf);
        if (end == lines.size()) return true;
        lines.remove_prefix(end + 1);
    }
}

void console_append(void*, rtos::log::Level level, const char* file, std::uint16_t line, std::uint32_t time_ms,
                    std::string_view lines) noexcept {
    const auto l = static_cast<std::size_t>(level) < rtos::log::level_names.size() ? static_cast<std::size_t>(level) : 5;
    const unsigned long time = time_ms > 99'999 ? time_ms / 1000 : time_ms;  // ab 100 s in Sekunden
    std::array<char, 64> prefix;
    const int n = std::snprintf(prefix.data(), prefix.size(),
                                colour ? "%6lu %s%s\x1b[0m \x1b[90m%-8.8s:%03u:\x1b[0m " : "%6lu %s%s %-8.8s:%03u: ", time,
                                colour ? colours[l] : "", rtos::log::level_names[l].data(), file, static_cast<unsigned>(line));
    if (n < 0) return;
    const std::string_view head{prefix.data(), std::min<std::size_t>(static_cast<std::size_t>(n), prefix.size() - 1)};
    const Size size = size_of(head.size(), lines);

    for (std::uint32_t waited_line = 0;; ++waited_line) {
        {
            firmware::Kernel::Lock lock;
            if (try_write(head, lines, size.bytes)) return;
            const bool may_wait = wait_enabled.load(std::memory_order_relaxed) && !firmware::Kernel::in_isr() &&
                                  waited_line < max_wait_line_ms && waited_ms < max_wait_total_ms;
            if (!may_wait) {
                lost += static_cast<std::uint32_t>(size.lines);
                return;
            }
            ++waited_ms;
        }
        kernel.sleep(1);  // die Konsole sendet weiter (Interrupt)
    }
}

std::uint32_t now_ms() noexcept { return kernel.now(); }

}  // namespace

void log_init() noexcept { rtos::log::set_sink({nullptr, &console_append, &now_ms}); }

void log_wait_for_console(bool wait) noexcept { wait_enabled.store(wait, std::memory_order_relaxed); }
