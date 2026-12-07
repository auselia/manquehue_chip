// Copyright 2026 Universidad de los Andes, Chile.
// SPDX-License-Identifier: SHL-0.51
//
// Driver of croc's pin control (rtl/obi_pinctrl) at PINCTRL_BASE_ADDR: the pin mux of the 12 dedicated pins and the
// 4-channel PWM. Polling, no interrupts.
// Author: Nicolás Villegas - Universidad de los Andes, Chile
//
// Header only (static inline): a program that does not use it gets no code from it.
// The core ignores byte strobes: write the registers only as full 32-bit words (reg32), never with sb or sh.
//
// Pin mux: PINMUX bit k = 1 gives dedicated pin k to GPIO 7 + k. The pad keeps its direction, so the pin works as a
// GPIO in that direction only (see the table in rtl/obi_pinctrl/obi_pinctrl.sv).
// SCK (k = 4, GPIO 11) has no pin mux: bit 4 always reads 0 and GPIO 11 reads 0. SCK carries the forwarded ADC
// clock. For a second SPI device, use rf_spi with NO_CS and drive its chip select from a GPIO (for example GPIO 15,
// the radio CS pin, with PINMUX bit 8).
//
// PWM: channel i drives GPIO pad i (i = 0 to 3) when EN bit i is 1. f_pwm = f_clk / ((PRESCALE + 1) * (PERIOD + 1)).
// The output is 1 while START_i <= counter < DUTY_i (inverted when POL bit i is 1). New PERIOD, START and DUTY values
// take effect at the end of a period, so a change does not make a glitch.

#pragma once

#include <stdint.h>
#include "config.h"
#include "util.h"

#define PINCTRL_PINMUX_REG_OFFSET     0x00 // [11:0] 1: pin k is GPIO 7 + k
#define PINCTRL_PWM_CTRL_REG_OFFSET   0x04 // [3:0] EN [7:4] POL [8] RUN [31:16] PRESCALE
#define PINCTRL_PWM_PERIOD_REG_OFFSET 0x08 // [15:0] last counter value
#define PINCTRL_PWM_DUTY0_REG_OFFSET  0x0C // DUTY_i at 0x0C + 4 * i
#define PINCTRL_PWM_COUNT_REG_OFFSET  0x1C // [15:0] counter, read only
#define PINCTRL_PWM_START0_REG_OFFSET 0x20 // START_i at 0x20 + 4 * i

#define PINCTRL_PINMUX_MASK 0xFEF // the bits that can be set: all but bit 4 (SCK)

// dedicated pins: bit k of PINMUX, GPIO 7 + k
#define PINMUX_UART_TX  (1 << 0)  // GPIO 7, output
#define PINMUX_UART_RX  (1 << 1)  // GPIO 8, input
#define PINMUX_I2C_SCL  (1 << 2)  // GPIO 9, open drain
#define PINMUX_I2C_SDA  (1 << 3)  // GPIO 10, open drain
#define PINMUX_SPI_SD_O (1 << 5)  // GPIO 12, output (MOSI)
#define PINMUX_SPI_SD_I (1 << 6)  // GPIO 13, input (MISO)
#define PINMUX_SPI_CS0  (1 << 7)  // GPIO 14, output (ADC CS)
#define PINMUX_SPI_CS1  (1 << 8)  // GPIO 15, output (radio CS)
#define PINMUX_RF_RSTN  (1 << 9)  // GPIO 16, output
#define PINMUX_RF_DIO0  (1 << 10) // GPIO 17, input
#define PINMUX_AFE_IRQ  (1 << 11) // GPIO 18, input

#define PWM_CHANNELS 4
#define PWM_CTRL_RUN (1 << 8)

// Gives the dedicated pins in mask to their GPIOs, the others to their peripherals. Returns the value set (bit 4 is
// always 0).
static inline uint32_t pinmux_set(uint32_t mask) {
    *reg32(PINCTRL_BASE_ADDR, PINCTRL_PINMUX_REG_OFFSET) = mask;
    return *reg32(PINCTRL_BASE_ADDR, PINCTRL_PINMUX_REG_OFFSET);
}

static inline uint32_t pinmux_get(void) {
    return *reg32(PINCTRL_BASE_ADDR, PINCTRL_PINMUX_REG_OFFSET);
}

// Sets the period of all channels: PERIOD + 1 steps of PRESCALE + 1 clocks each.
static inline void pwm_set_period(uint16_t period) {
    *reg32(PINCTRL_BASE_ADDR, PINCTRL_PWM_PERIOD_REG_OFFSET) = period;
}

// Channel ch is 1 while start <= counter < duty. start = 0: 1 from the start of the period. duty <= start: always 0.
static inline void pwm_set_channel(int ch, uint16_t start, uint16_t duty) {
    *reg32(PINCTRL_BASE_ADDR, PINCTRL_PWM_START0_REG_OFFSET + 4 * ch) = start;
    *reg32(PINCTRL_BASE_ADDR, PINCTRL_PWM_DUTY0_REG_OFFSET + 4 * ch) = duty;
}

// Starts the counter. en: the channels that drive their pads (bit i: GPIO pad i). pol: the inverted channels.
static inline void pwm_start(uint16_t prescale, uint32_t en, uint32_t pol) {
    *reg32(PINCTRL_BASE_ADDR, PINCTRL_PWM_CTRL_REG_OFFSET) =
        ((uint32_t)prescale << 16) | PWM_CTRL_RUN | ((pol & 0xF) << 4) | (en & 0xF);
}

// Stops the counter and gives the pads back to the GPIO block. The counter goes to 0 and the outputs to 0.
static inline void pwm_stop(void) {
    *reg32(PINCTRL_BASE_ADDR, PINCTRL_PWM_CTRL_REG_OFFSET) = 0;
}

static inline uint32_t pwm_count(void) {
    return *reg32(PINCTRL_BASE_ADDR, PINCTRL_PWM_COUNT_REG_OFFSET);
}
