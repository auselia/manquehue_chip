// Coverage program 4: the 7 GPIOs of the chip (croc_soc GpioCount = 7; run_cov.sh DUT_GPIO=7).
// Test bench loopback (croc_vip): pins in pairs (i, i+4), both directions, where the driving pin is an enabled
// output. With 7 pins: 0-4, 1-5, 2-6. Pin 3 has no partner.
//   1 registers: write 1s and 0s, read back; bits 19 to 31 read 0 (GPIO 7 to 18 are the pin-mux pins, PINMUX 0)
//   2 outputs 0 to 2: all 8 patterns, read on pins 4 to 6; toggle register
//   3 enable: a disabled input reads 0, a disabled output does not drive
//   4 interrupts on pins 4 to 6: rising and falling edges, status cleared on read, the core interrupt (fast IRQ 18);
//     none on a masked pin, none on a pin set as output
//   5 reverse direction: outputs 4 to 6, inputs 0 to 2, all 8 patterns and rising-edge interrupts on pins 0 to 2
// Prints "COV GPIO OK" or "COV GPIO FAIL <mask>" and returns the mask.
// Author: Nicolás Villegas - Universidad de los Andes, Chile
#include "cov_common.h"

#define G_DIR  (GPIO + 0x000)
#define G_EN   (GPIO + 0x080)
#define G_IN   (GPIO + 0x100)
#define G_OUT  (GPIO + 0x180)
#define G_TGL  (GPIO + 0x200)
#define G_IEN  (GPIO + 0x280)
#define G_IST  (GPIO + 0x300)
#define G_EDGE (GPIO + 0x380)

static volatile uint32_t n_irq, st_irq;

void croc_interrupt_handler(uint32_t id) {
  if (id == 18) { n_irq++; st_irq |= R32(G_IST); }                    // status: clear on read
}

static uint32_t in_hi(void) { spin(10); return (R32(G_IN) >> 4) & 7u; } // 2 sync stages and an edge flop

int main(void) {
  uint32_t fail = 0;
  n_irq = 0; st_irq = 0;                                               // crt0 does not clear .bss
  uart_setup(0x03);

  // 1 registers
  static const uint32_t regs[] = {G_DIR, G_EN, G_OUT, G_IEN, G_EDGE};
  for (unsigned i = 0; i < sizeof regs / sizeof regs[0]; i++) {
    R32(regs[i]) = 0xFFFFFFFFu;
    if (R32(regs[i]) != 0x7FFFFu) fail |= 1u << 0;           // 19 GPIOs: 7 pads and 12 pin-mux pins
    R32(regs[i]) = 0x55u;
    if (R32(regs[i]) != 0x55u) fail |= 1u << 0;
    R32(regs[i]) = 0;
    if (R32(regs[i]) != 0) fail |= 1u << 0;
  }
  (void)R32(G_IST);

  // 2 outputs 0..3, inputs 4..6
  R32(G_EN)  = 0x7F;
  R32(G_DIR) = 0x0F;
  for (uint32_t p = 0; p < 8; p++) {
    R32(G_OUT) = p | 0x8u;
    if (in_hi() != p) fail |= 1u << 1;
    if ((R32(G_IN) & 0x0F) != 0) fail |= 1u << 1;                      // outputs read 0 in GPIO_IN
  }
  R32(G_OUT) = 0x5;
  R32(G_TGL) = 0x7;                                                    // 5 -> 2
  if (R32(G_OUT) != 0x2 || in_hi() != 2) fail |= 1u << 1;
  R32(G_TGL) = 0x8;                                                    // pin 3
  R32(G_TGL) = 0x8;
  R32(G_TGL) = 0x70;                                                   // toggle on inputs: no effect
  if (R32(G_OUT) != 0x2) fail |= 1u << 1;

  // 3 enable
  R32(G_OUT) = 0x7;
  if (in_hi() != 7) fail |= 1u << 2;
  R32(G_EN) = 0x0F;                                                    // inputs disabled: read 0
  if (in_hi() != 0) fail |= 1u << 2;
  R32(G_EN) = 0x7F;
  R32(G_EN) = 0x78;                                                    // outputs 0..2 disabled: do not drive
  if (in_hi() != 0) fail |= 1u << 2;
  R32(G_EN) = 0x7F;
  if (in_hi() != 7) fail |= 1u << 2;

  // 4 interrupts
  R32(G_OUT) = 0;
  spin(10);
  (void)R32(G_IST);
  CSR_SET(mie, 1u << 18);
  CSR_SET(mstatus, 1u << 3);
  R32(G_EDGE) = 0x70;                                                  // rising
  R32(G_IEN)  = 0x70;
  for (uint32_t b = 0; b < 3; b++) {
    st_irq = 0;
    R32(G_OUT) = 1u << b;
    spin(20);
    if (st_irq != (0x10u << b)) fail |= 1u << 3;
    R32(G_OUT) = 0;                                                    // falling: masked by the edge setting
    spin(20);
  }
  if (n_irq != 3) fail |= 1u << 3;
  R32(G_EDGE) = 0;                                                     // falling
  R32(G_OUT) = 0x7;
  spin(20);
  st_irq = 0;
  R32(G_OUT) = 0;
  spin(20);
  if (st_irq != 0x70) fail |= 1u << 4;
  if (R32(G_IST) != 0) fail |= 1u << 4;                                // cleared on read
  // masked pin and output pin: no interrupt
  uint32_t n0 = n_irq;
  R32(G_IEN) = 0x60;                                                   // pin 4 masked
  R32(G_OUT) = 0x1; spin(20); R32(G_OUT) = 0; spin(20);
  R32(G_IEN) = 0x70;
  R32(G_DIR) = 0x1F;                                                   // pin 4 as output
  R32(G_OUT) = 0x1; spin(20); R32(G_OUT) = 0; spin(20);
  if (n_irq != n0) fail |= 1u << 5;

  // 5 reverse: pins 4..6 drive 0..2
  R32(G_IEN) = 0;
  R32(G_OUT) = 0;
  R32(G_DIR) = 0x70;
  for (uint32_t p = 0; p < 8; p++) {
    R32(G_OUT) = p << 4;
    spin(10);
    if ((R32(G_IN) & 0x7Fu) != p) fail |= 1u << 6;
  }
  R32(G_OUT) = 0;
  spin(10);
  (void)R32(G_IST);
  R32(G_EDGE) = 0x07;
  R32(G_IEN) = 0x07;
  n0 = n_irq; st_irq = 0;
  R32(G_OUT) = 0x70; spin(20);
  if (st_irq != 0x07 || n_irq == n0) fail |= 1u << 6;
  R32(G_OUT) = 0; spin(20);
  CSR_CLEAR(mstatus, 1u << 3);
  R32(G_IEN) = 0; R32(G_EDGE) = 0; R32(G_OUT) = 0; R32(G_DIR) = 0; R32(G_EN) = 0;

  if (fail) { puts_("COV GPIO FAIL "); puthex(fail); putc_('\n'); }
  else puts_("COV GPIO OK\n");
  flush_();
  return (int)fail;
}
