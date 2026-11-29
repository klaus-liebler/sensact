#pragma once
// Der Kernel der Station (rtoos auf dem Cortex-M3 des F103 bzw. dem Cortex-M4F des F407) - fuer die
// Teile, die ihn brauchen (Log-Sperre, Sperre der I2C-Baenke). Der Chip kommt aus dem Build
// (SENSACT_CHIP_STM32F103 / SENSACT_CHIP_STM32F407, CMakeLists.txt).
#include <cstddef>

#if defined(SENSACT_CHIP_STM32F407)
#include "rtos/port/cm4/port.hpp"
#elif defined(SENSACT_CHIP_STM32F103)
#include "rtos/port/cm3/port.hpp"
#else
#error "SENSACT_CHIP_STM32F103 oder SENSACT_CHIP_STM32F407 fehlt (CMakeLists.txt)"
#endif
#include "rtos/rtos.hpp"

namespace firmware {

struct KernelConfig : rtos::DefaultConfig {
    static constexpr std::size_t max_threads = 2;  // App-Thread, IO-Thread (I2C-Baenke)
    static constexpr std::size_t priority_levels = 8;
    static constexpr std::size_t notify_slots = 1;
    static constexpr std::size_t timer_wheel_slots = 8;
    static constexpr std::size_t idle_stack_bytes = 256;
};

#if defined(SENSACT_CHIP_STM32F407)
using Port = rtos::port::cm4::Cm4Port;
#define SENSACT_BIND_KERNEL(k) RTOS_CM4_BIND_KERNEL(k)
#else
using Port = rtos::port::cm3::Cm3Port;
#define SENSACT_BIND_KERNEL(k) RTOS_CM3_BIND_KERNEL(k)
#endif
using Kernel = rtos::Kernel<Port, KernelConfig>;

}  // namespace firmware

extern firmware::Kernel kernel;
