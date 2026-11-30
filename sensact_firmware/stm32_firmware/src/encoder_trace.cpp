#include "encoder_trace.hpp"

#include <rtos/log/log.hpp>

#include <array>
#include <atomic>
#include <cstdio>

#include "firmware.hpp"
#include "rtos/port/cortex_m/cycle_counter.hpp"
#include "rtos/port/cortex_m/registers.hpp"

namespace sensact::stm32::encoder_trace {
namespace {

namespace cm = rtos::port::cortex_m;
using EXTI_IMR = cm::Reg<0x4001'0400>;
using EXTI_RTSR = cm::Reg<0x4001'0408>;
using EXTI_FTSR = cm::Reg<0x4001'040C>;
using EXTI_PR = cm::Reg<0x4001'0414>;
using GPIOA_IDR = cm::Reg<0x4001'0808>;
constexpr unsigned irq_exti0 = 6, irq_exti1 = 7;
constexpr std::uint32_t cycles_per_us = 72;  // sensactUp02: 72 MHz

struct Edge {
    std::uint32_t cycles;
    std::uint8_t ab;
};
std::array<Edge, 128> ring{};  // 1 KB: der F103 hat 20 KB RAM, davon ist fast alles verplant
std::atomic<std::uint32_t> head{0};       // naechster Schreibplatz (nur ISR)
std::uint32_t tail = 0;                    // naechster Leseplatz (nur App-Thread)
std::atomic<std::uint32_t> last_edge_ms{0};
std::atomic<std::uint32_t> dropped{0};

void record() noexcept {
    const std::uint32_t idr = GPIOA_IDR::read();
    const std::uint32_t h = head.load(std::memory_order_relaxed);
    if (h - tail >= ring.size()) {
        dropped.fetch_add(1, std::memory_order_relaxed);
    } else {
        ring[h % ring.size()] = Edge{cm::CycleCounter::now(), static_cast<std::uint8_t>(((idr & 1u) << 1) | ((idr >> 1) & 1u))};
        head.store(h + 1, std::memory_order_release);
    }
}

}  // namespace

void start() noexcept {
    EXTI_RTSR::write(EXTI_RTSR::read() | 3u);
    EXTI_FTSR::write(EXTI_FTSR::read() | 3u);
    EXTI_PR::write(3u);
    EXTI_IMR::write(EXTI_IMR::read() | 3u);
    cm::nvic::ipr(irq_exti0) = firmware::Port::priority(5);
    cm::nvic::ipr(irq_exti1) = firmware::Port::priority(5);
    cm::nvic::enable(irq_exti0);
    cm::nvic::enable(irq_exti1);
    RTOS_LOG_INFO("encoder trace on: E1 A=PA0 B=PA1, every edge");
}

void dump(std::uint32_t now_ms) noexcept {
    const std::uint32_t h = head.load(std::memory_order_acquire);
    if (h == tail) return;
    if (now_ms - last_edge_ms.load(std::memory_order_relaxed) < 300) return;  // noch in Bewegung
    char line[120];
    std::size_t len = 0;
    std::uint32_t prev = ring[tail % ring.size()].cycles;
    const std::uint32_t n = h - tail;
    RTOS_LOG_INFO("ENC %lu edges, dropped %lu", static_cast<unsigned long>(n),
                  static_cast<unsigned long>(dropped.exchange(0)));
    for (; tail != h; ++tail) {
        const Edge e = ring[tail % ring.size()];
        const std::uint32_t us = (e.cycles - prev) / cycles_per_us;
        prev = e.cycles;
        len += static_cast<std::size_t>(std::snprintf(line + len, sizeof line - len, " +%lu:%u%u",
                                                      static_cast<unsigned long>(us), (e.ab >> 1) & 1u, e.ab & 1u));
        if (len > sizeof line - 20) {
            RTOS_LOG_INFO("ENC%s", line);
            len = 0;
        }
    }
    if (len > 0) RTOS_LOG_INFO("ENC%s", line);
}

void on_edge(unsigned line, std::uint32_t now_ms) noexcept {
    EXTI_PR::write(1u << line);  // Anforderung loeschen (rc_w1)
    record();
    last_edge_ms.store(now_ms, std::memory_order_relaxed);
}

}  // namespace sensact::stm32::encoder_trace
