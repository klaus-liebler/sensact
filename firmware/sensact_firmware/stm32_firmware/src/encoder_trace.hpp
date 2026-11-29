#pragma once
// Diagnose fuer den Drehgeber E1 (sensactUp02: Spur A = PA0/TIM2_CH1, Spur B = PA1/TIM2_CH2):
// jede Flanke beider Spuren per EXTI mit Zeitstempel (DWT-Zyklen) und beiden Pegeln, auch jedes
// Prellen (EXTI hat kein Filter). Nach einer Drehpause schreibt dump() den Verlauf auf die Konsole:
//   ENC +<us seit voriger Flanke>:<AB> ...      (AB: Pegel A und B, 1 = high)
// Nur mit der CMake-Option SENSACT_ENCODER_TRACE=ON (Preset-Cache) - zum Messen, nicht im Betrieb.
// Register nach RM0008 (EXTI 10.3, AFIO_EXTICR1 9.4.3: Leitungen 0/1 stehen nach Reset auf Port A).
#include <cstdint>

namespace sensact::stm32::encoder_trace {

/// EXTI-Leitungen 0 und 1 auf beide Flanken, Interrupts EXTI0/EXTI1 an.
void start() noexcept;
/// Im App-Thread regelmaessig: gibt den Verlauf aus, sobald 300 ms keine Flanke kam.
void dump(std::uint32_t now_ms) noexcept;
/// Aus EXTI0_IRQHandler/EXTI1_IRQHandler (line 0 bzw. 1).
void on_edge(unsigned line, std::uint32_t now_ms) noexcept;

}  // namespace sensact::stm32::encoder_trace
