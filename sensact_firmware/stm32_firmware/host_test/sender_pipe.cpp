// Der Sende-Automat des ESP32-Gateways (boot/boot_sender.hpp) als Kommandozeilenprogramm, fuer die
// Uebertragung in den Emulator (emulation/flash_over_can.py): je Zeile auf stdin ein empfangener
// CAN-Frame "ID DATEN" (hex), auf stdout "TX ID DATEN" fuer jeden zu sendenden Frame, "STATE name
// bytes size" bei jedem Zustandswechsel und am Ende "RESULT DONE|FAILED text". Zeit: steady_clock.
//
//   sender_pipe <paket.bin> [--station N] [--force] [--no-reboot]
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "boot_sender.hpp"

using namespace sensact::boot;

namespace {
std::mutex rx_mutex;
std::deque<Frame> rx;
std::atomic<bool> stdin_open{true};

bool send(void*, const Frame& f) {
    std::printf("TX %08X ", static_cast<unsigned>(f.id));
    for (int i = 0; i < f.length; ++i) std::printf("%02X", f.data[i]);
    std::printf("\n");
    std::fflush(stdout);
    return true;
}

void read_stdin() {
    std::string line;
    while (std::getline(std::cin, line)) {
        const auto space = line.find(' ');
        if (line.empty()) continue;
        Frame f;
        f.id = static_cast<std::uint32_t>(std::stoul(line.substr(0, space), nullptr, 16));
        const std::string d = space == std::string::npos ? "" : line.substr(space + 1);
        f.length = static_cast<std::uint8_t>(d.size() / 2 > 8 ? 8 : d.size() / 2);
        for (int i = 0; i < f.length; ++i) f.data[i] = static_cast<std::uint8_t>(std::stoul(d.substr(2 * i, 2), nullptr, 16));
        std::lock_guard<std::mutex> lock(rx_mutex);
        rx.push_back(f);
    }
    stdin_open = false;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "sender_pipe <paket.bin> [--station N] [--force] [--no-reboot]\n");
        return 2;
    }
    std::ifstream in(argv[1], std::ios::binary);
    std::vector<std::uint8_t> image((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    int station = -1;
    bool force = false, reboot = true;
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--station") == 0 && i + 1 < argc) station = std::atoi(argv[++i]);
        if (std::strcmp(argv[i], "--force") == 0) force = true;
        if (std::strcmp(argv[i], "--no-reboot") == 0) reboot = false;
    }
    const auto t0 = std::chrono::steady_clock::now();
    auto now = [&] {
        return static_cast<std::uint32_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    };
    Sender s(send, nullptr);
    if (!s.start(image.data(), static_cast<std::uint32_t>(image.size()), station, force, now(), reboot)) {
        std::printf("RESULT FAILED %s\n", s.error());
        return 1;
    }
    std::thread reader(read_stdin);
    reader.detach();
    SendState last = SendState::Idle;
    while (s.busy()) {
        {
            std::lock_guard<std::mutex> lock(rx_mutex);
            while (!rx.empty()) {
                s.on_frame(rx.front(), now());
                rx.pop_front();
            }
        }
        s.poll(now());
        if (s.state() != last) {
            last = s.state();
            std::printf("STATE %s %u %u\n", state_name(last), static_cast<unsigned>(s.bytes_done()), static_cast<unsigned>(s.size()));
            std::fflush(stdout);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::printf("STATE %s %u %u\n", state_name(s.state()), static_cast<unsigned>(s.bytes_done()), static_cast<unsigned>(s.size()));
    std::printf("RESULT %s station %u%s%s (repeated windows %u)\n", s.state() == SendState::Done ? "DONE" : "FAILED", s.node(),
                s.up_to_date() ? " up to date" : "", s.state() == SendState::Done ? "" : (std::string(" ") + s.error()).c_str(),
                static_cast<unsigned>(s.repeated_windows()));
    std::fflush(stdout);
    std::_Exit(s.state() == SendState::Done ? 0 : 1);  // der Lesefaden haengt in getline
}
