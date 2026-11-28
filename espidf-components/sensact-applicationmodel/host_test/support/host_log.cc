// Sink fuer das rtoos-Log (RTOS_LOG_*) der Apps in den Host-Tests. Standardmaessig still; mit der
// Umgebungsvariable SENSACT_TEST_LOG=1 gehen alle Zeilen auf stdout (hilfreich beim Debuggen eines
// fehlschlagenden Tests), im Konsolenformat von rtoos, ohne Farben.
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <rtos/log/log.hpp>

namespace
{
    void stdout_append(void *, rtos::log::Level level, const char *file, std::uint16_t line, std::uint32_t time_ms,
                       std::string_view lines) noexcept
    {
        bool first = true;
        for (;;)
        {
            const std::size_t end = std::min(lines.find('\n'), lines.size());
            rtos::log::Record r{0, time_ms, level, !first, line, file, lines.substr(0, end)};
            std::array<char, 256> out;
            const std::size_t n = rtos::log::format_line(r, out, false);
            std::fwrite(out.data(), 1, n, stdout);
            if (end == lines.size())
                break;
            lines.remove_prefix(end + 1);
            first = false;
        }
    }

    const bool installed = [] {
        const char *v = std::getenv("SENSACT_TEST_LOG");
        if (v != nullptr && std::strcmp(v, "0") != 0)
        {
            rtos::log::set_sink({nullptr, &stdout_append, nullptr});
            rtos::log::set_level(rtos::log::Level::Trace);
        }
        return true;
    }();
}
