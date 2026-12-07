// Copyright 2026 Universidad de los Andes, Chile.
// SPDX-License-Identifier: SHL-0.51
//
// Driver of croc's watchdog (rtl/obi_wdt) at WDT_BASE_ADDR.
// Author: Nicolás Villegas - Universidad de los Andes, Chile
//
// Header only (static inline): a program that does not use it gets no code from it.
// The core ignores byte strobes: write the registers only as full 32-bit words (reg32), never with sb or sh.
//
// When it is on, the watchdog counts down from LOAD, one step every clock. wdt_kick() loads it again. At 0 it resets
// the chip for 16 clocks: everything except the debug module and the watchdog, and the core boots again from the
// bootrom. After that, the watchdog is off and wdt_was_reset() is 1.
// - It stops while the debugger halts the core, so a breakpoint does not reset the chip.
// - It cannot reset the chip in test mode (testmode_i = 1).
// - Lock: after wdt_start(load, 1), the watchdog cannot be stopped or changed until the next reset.
// - Timeout range: 1 to 2^32 - 1 clocks (about 214 s at 20 MHz). Reset value of LOAD: 0x0100_0000 (0.84 s at 20 MHz).

#pragma once

#include <stdint.h>
#include "config.h"
#include "util.h"

#define WDT_CTRL_REG_OFFSET   0x00 // [0] EN [1] LOCK (write 1 only)
#define WDT_LOAD_REG_OFFSET   0x04 // timeout in clock cycles
#define WDT_KICK_REG_OFFSET   0x08 // write WDT_KICK_KEY: COUNT = LOAD
#define WDT_COUNT_REG_OFFSET  0x0C // clocks left, read only
#define WDT_STATUS_REG_OFFSET 0x10 // [0] WDT_RESET, write 1 to clear

#define WDT_CTRL_EN       (1 << 0)
#define WDT_CTRL_LOCK     (1 << 1)
#define WDT_STATUS_RESET  (1 << 0)
#define WDT_KICK_KEY      0x5A5AA5A5u

// Starts the watchdog with a timeout of load clock cycles. lock = 1: it cannot be stopped until the next reset.
static inline void wdt_start(uint32_t load, int lock) {
    *reg32(WDT_BASE_ADDR, WDT_LOAD_REG_OFFSET) = load;
    *reg32(WDT_BASE_ADDR, WDT_CTRL_REG_OFFSET) = WDT_CTRL_EN | (lock ? WDT_CTRL_LOCK : 0);
}

// Has no effect when the watchdog is locked.
static inline void wdt_stop(void) {
    *reg32(WDT_BASE_ADDR, WDT_CTRL_REG_OFFSET) = 0;
}

static inline void wdt_kick(void) {
    *reg32(WDT_BASE_ADDR, WDT_KICK_REG_OFFSET) = WDT_KICK_KEY;
}

static inline uint32_t wdt_count(void) {
    return *reg32(WDT_BASE_ADDR, WDT_COUNT_REG_OFFSET);
}

// 1 when the last reset came from the watchdog (kept until wdt_clear_reset() or a power-on reset).
static inline int wdt_was_reset(void) {
    return *reg32(WDT_BASE_ADDR, WDT_STATUS_REG_OFFSET) & WDT_STATUS_RESET;
}

static inline void wdt_clear_reset(void) {
    *reg32(WDT_BASE_ADDR, WDT_STATUS_REG_OFFSET) = WDT_STATUS_RESET;
}
