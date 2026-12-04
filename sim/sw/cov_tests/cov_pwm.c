// PWM and registers of the pin control (obi_pinctrl, 0x0300_6000), and the rf_spi NO_CS bit. The pin mux itself:
// cov_pinmux.c. Test bench: GPIO loopback pins (i, i+4).
//   1 registers: PINMUX and the PWM registers read back, byte write
//   2 PWM: channels 0 to 2 on pads 0 to 2, measured on pins 4 to 6: duty 24, 48, 72 of 97 (+-6 %), POL inverts,
//     DUTY 0 is always 0, DUTY > PERIOD always 1
//   4 half-bridge pair: channel 0 the high-side gate (POL 1, low = on) in [5, 40), channel 1 the low-side gate
//     in [45, 92), PERIOD 96: never both on, dead time 15 of 97 steps (+-6 %)
//   3 rf_spi NO_CS: a 2-byte transfer ends (DONE) and the radio CS (GPIO 15 input) stays high during it
// Prints "COV PWM OK" or "COV PWM FAIL <mask>" and returns the mask.
// Author: Nicolás Villegas - Universidad de los Andes, Chile
#include "cov_common.h"

#define PINCTRL   0x03006000u
#define P_MUX     (PINCTRL + 0x00)
#define P_CTRL    (PINCTRL + 0x04)
#define P_PERIOD  (PINCTRL + 0x08)
#define P_DUTY(i) (PINCTRL + 0x0C + 4 * (i))
#define P_COUNT   (PINCTRL + 0x1C)
#define P_START(i) (PINCTRL + 0x20 + 4 * (i))

#define G_DIR (GPIO + 0x000)
#define G_EN  (GPIO + 0x080)
#define G_IN  (GPIO + 0x100)
#define G_OUT (GPIO + 0x180)

#define RF_CTRL (SPIBLK + 0x00)
#define RF_STAT (SPIBLK + 0x04)
#define RF_CMD  (SPIBLK + 0x08)
#define RF_DATA (SPIBLK + 0x0C)
#define RF_IRQS (SPIBLK + 0x14)

static uint32_t gin(uint32_t bit) { spin(4); return (R32(G_IN) >> bit) & 1u; }

int main(void) {
  uint32_t fail = 0;
  uart_setup(0x03);

  // 1 registers (the muxed output pins stay high: their GPIOs are not enabled outputs)
  R32(P_MUX) = 0xFFFFFFFFu;
  if (R32(P_MUX) != 0xFEFu) fail |= 1u << 0;                              // bit 4 (SCK): no mux
  R32(P_MUX) = 0;
  R32(P_PERIOD) = 0x1234;
  R32(P_DUTY(3)) = 0xBEEF;
  R32(P_START(2)) = 0xCAFE;
  if (R32(P_PERIOD) != 0x1234 || R32(P_DUTY(3)) != 0xBEEF || R32(P_START(2)) != 0xCAFE) fail |= 1u << 0;
  R32(P_START(2)) = 0;
  R8(P_CTRL + 2) = 0x5A;                                               // byte write: PRESCALE[7:0] only
  if (R32(P_CTRL) != 0x005A0000u) fail |= 1u << 0;
  R32(P_CTRL) = 0;

  // 2 PWM on pads 0 to 2, read on pins 4 to 6
  R32(G_EN)  = 0x70;
  R32(G_DIR) = 0;
  R32(P_PERIOD) = 96;                                                  // 97 clocks, prime: the sampling does not alias
  R32(P_DUTY(0)) = 24;
  R32(P_DUTY(1)) = 48;
  R32(P_DUTY(2)) = 72;
  R32(P_CTRL) = (1u << 8) | 0x7;                                       // RUN, EN 0 to 2, PRESCALE 0
  uint32_t hi[3] = {0, 0, 0};
  for (uint32_t n = 0; n < 3000; n++) {
    uint32_t v = R32(G_IN);
    hi[0] += (v >> 4) & 1u;  hi[1] += (v >> 5) & 1u;  hi[2] += (v >> 6) & 1u;
    if (n & 1) spin(1);
  }
  // expected 3000 x 24/97 = 742, x 48/97 = 1485, x 72/97 = 2227; +-180 (6 %)
  static const uint32_t want[3] = {742, 1485, 2227};
  for (int i = 0; i < 3; i++) if (hi[i] + 180 < want[i] || hi[i] > want[i] + 180) fail |= 1u << 4;
  R32(P_DUTY(0)) = 0;                                                  // always 0
  R32(P_DUTY(1)) = 200;                                                // above PERIOD: always 1
  R32(P_CTRL) = (1u << 8) | (0x4u << 4) | 0x7;                         // POL 2: channel 2 inverted
  spin(200);                                                           // the new values are taken at the wrap
  uint32_t or_ = 0, and_ = 0xFFFFFFFFu, inv = 0;
  for (uint32_t n = 0; n < 500; n++) {
    uint32_t v = R32(G_IN);
    or_ |= v;  and_ &= v;  inv += (v >> 6) & 1u;
  }
  if ((or_ >> 4) & 1u) fail |= 1u << 5;                                // channel 0 never 1
  if (!((and_ >> 5) & 1u)) fail |= 1u << 5;                            // channel 1 always 1
  if (inv + 60 < 500 - 371 || inv > 500 - 371 + 60) fail |= 1u << 5;   // channel 2: 1 - 72/97 of the time
  R32(P_CTRL) = 0;
  if (R32(P_COUNT) != 0) fail |= 1u << 5;                              // stopped: counter at 0

  // 4 half-bridge pair with dead time (pad 0 -> pin 4: high side, pad 1 -> pin 5: low side)
  R32(P_START(0)) = 5;   R32(P_DUTY(0)) = 40;
  R32(P_START(1)) = 45;  R32(P_DUTY(1)) = 92;
  R32(P_CTRL) = (1u << 8) | (0x1u << 4) | 0x3;                         // RUN, POL 0, EN 0 and 1
  spin(100);
  uint32_t both = 0, dead = 0, hs = 0;
  for (uint32_t k = 0; k < 3000; k++) {
    uint32_t v = R32(G_IN), h_on = !((v >> 4) & 1u), l_on = (v >> 5) & 1u;
    both += h_on & l_on;  dead += !h_on & !l_on;  hs += h_on;
    if (k & 1) spin(1);
  }
  // dead 3000 x 15/97 = 464, high side 3000 x 35/97 = 1082
  if (both || dead + 180 < 464 || dead > 464 + 180 || hs + 180 < 1082 || hs > 1082 + 180) fail |= 1u << 7;
  R32(P_CTRL) = 0;
  R32(P_START(0)) = 0;  R32(P_START(1)) = 0;
  R32(G_EN) = 0;

  // 3 rf_spi NO_CS: CS1 (GPIO 15, read back from the pin) stays high during a transfer
  R32(G_EN) = 1u << 15;
  R32(RF_CTRL) = 1u | (1u << 20) | (3u << 8);                          // EN, NO_CS, CLKDIV 3
  R32(RF_IRQS) = 0x1F;
  R32(RF_DATA) = 0x42;
  R32(RF_DATA) = 0x00;
  R32(RF_CMD)  = 2;
  uint32_t cs_low = 0, n = 0;
  while (!(R32(RF_IRQS) & 1u) && n++ < 20000) cs_low |= !gin(15);
  if (!(R32(RF_IRQS) & 1u) || cs_low) fail |= 1u << 6;
  (void)R32(RF_DATA);  (void)R32(RF_DATA);
  if ((R32(RF_CTRL) >> 20 & 1u) != 1u) fail |= 1u << 6;
  R32(RF_CTRL) = 0;
  R32(G_EN) = 0;

  if (fail) { puts_("COV PWM FAIL "); puthex(fail); putc_('\n'); }
  else puts_("COV PWM OK\n");
  flush_();
  return (int)fail;
}
