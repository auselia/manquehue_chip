// Pin mux (obi_pinctrl PINMUX, 0x0300_6000): dedicated pins as GPIO, checked against the device models of the test
// bench. GPIO 7 + k is dedicated pin k when PINMUX bit k is 1 (table in rtl/obi_pinctrl/obi_pinctrl.sv).
//   1 GPIO chip select with the hardware SPI: rf_spi with NO_CS (its CS pin stays high), the radio CS pin as GPIO 15.
//     Read of the SX1276 model RegVersion (0x42): 0x12. SCK has no pin mux (a forwarded clock): PINMUX bit 4 reads 0
//   2 I2C by GPIO, open drain: SCL (GPIO 9), SDA (10). DIR = 1 with OUT = 0 pulls the line low, DIR = 0 releases it
//     and reads it. Address 0x50 (write) gets an ACK from the target model, address 0x58 gets none
//   3 inputs: GPIO 8 (uart_rx) reads the idle UART line 1, GPIO 17 (rf_dio0) reads 0
//   4 UART TX by GPIO 7: the result line is bit-banged at 113636 baud (176 clocks per bit at 20 MHz), so the test
//     bench UART reader prints it only if the mux works
// Prints "COV PINMUX OK" or "COV PINMUX FAIL <mask>" (bit-banged) and returns the mask.
// Author: Nicolás Villegas - Universidad de los Andes, Chile
#include "cov_common.h"

#define P_MUX (0x03006000u)
#define G_DIR (GPIO + 0x000)
#define G_EN  (GPIO + 0x080)
#define G_IN  (GPIO + 0x100)
#define G_OUT (GPIO + 0x180)

#define TX   7
#define RX   8
#define SCL  9
#define SDA  10
#define CS1  15
#define DIO0 17

static uint32_t out_v, dir_v;
static void set_out(uint32_t pin, uint32_t v) { out_v = v ? out_v | (1u << pin) : out_v & ~(1u << pin); R32(G_OUT) = out_v; }
static void set_dir(uint32_t pin, uint32_t v) { dir_v = v ? dir_v | (1u << pin) : dir_v & ~(1u << pin); R32(G_DIR) = dir_v; }
static uint32_t pin(uint32_t p) { spin(3); return (R32(G_IN) >> p) & 1u; }   // 2 sync stages

#define RF_CTRL (SPIBLK + 0x00)
#define RF_CMD  (SPIBLK + 0x08)
#define RF_DATA (SPIBLK + 0x0C)
#define RF_IRQS (SPIBLK + 0x14)

// open drain: low = drive (DIR 1, OUT 0), high = release (DIR 0, the pull-up)
static void od(uint32_t p, uint32_t v) { set_dir(p, !v); spin(6); }
static uint32_t i2c_addr(uint32_t byte) {                                 // START, 8 bits, ACK bit, STOP
  od(SDA, 0);  od(SCL, 0);
  for (int i = 7; i >= 0; i--) { od(SDA, (byte >> i) & 1u);  od(SCL, 1);  od(SCL, 0); }
  od(SDA, 1);  od(SCL, 1);
  uint32_t ack = !pin(SDA);
  od(SCL, 0);  od(SDA, 0);  od(SCL, 1);  od(SDA, 1);                      // STOP
  return ack;
}

static uint32_t t_bit;                                                    // time of the next bit edge (mcycle)
static void tx_bit(uint32_t v) {                                          // absolute times: no drift
  while ((int32_t)(CSR_READ(mcycle) - t_bit) < 0) {}
  set_out(TX, v);
  t_bit += 176;
}
static void bb_putc(char c) {
  tx_bit(0);
  for (int i = 0; i < 8; i++) tx_bit(((uint8_t)c >> i) & 1u);
  tx_bit(1);
}
static void bb_puts(const char *s) { while (*s) bb_putc(*s++); }

int main(void) {
  uint32_t fail = 0;
  out_v = (1u << TX) | (1u << CS1);                                       // idle levels first
  dir_v = (1u << TX) | (1u << CS1);
  R32(G_OUT) = out_v;
  R32(G_DIR) = dir_v;
  R32(G_EN)  = dir_v | (1u << SCL) | (1u << SDA) | (1u << RX) | (1u << DIO0);
  const uint32_t mux = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 8) | (1u << 10);
  R32(P_MUX) = mux | (1u << 4);                                           // bit 4 (SCK) cannot be set
  if (R32(P_MUX) != mux) fail |= 1u << 4;

  // 1 SPI with a GPIO chip select: RegVersion of the radio
  R32(RF_CTRL) = 1u | (1u << 20) | (3u << 8);                             // EN, NO_CS, CLKDIV 3
  R32(RF_IRQS) = 0x1F;
  set_out(CS1, 0);
  R32(RF_DATA) = 0x42;
  R32(RF_DATA) = 0x00;
  R32(RF_CMD)  = 2;
  uint32_t n = 0;
  while (!(R32(RF_IRQS) & 1u) && n++ < 20000) {}
  set_out(CS1, 1);
  (void)R32(RF_DATA);
  uint32_t ver = R32(RF_DATA) & 0xFFu;
  R32(RF_CTRL) = 0;
  if (ver != 0x12) fail |= 1u << 0;

  // 2 I2C: ACK from 0x50, none from 0x58
  if (!pin(SCL) || !pin(SDA)) fail |= 1u << 1;                            // released: pull-ups
  if (!i2c_addr(0x50 << 1)) fail |= 1u << 1;
  if (i2c_addr(0x58 << 1)) fail |= 1u << 2;

  // 3 inputs
  if (!pin(RX) || pin(DIO0)) fail |= 1u << 3;

  // 4 result by GPIO 7 on the UART TX pin
  t_bit = CSR_READ(mcycle) + 176;
  tx_bit(1);  tx_bit(1);
  if (fail) {
    bb_puts("COV PINMUX FAIL ");
    for (int i = 28; i >= 0; i -= 4) bb_putc("0123456789abcdef"[(fail >> i) & 0xF]);
    bb_putc(' ');
    for (int i = 4; i >= 0; i -= 4) bb_putc("0123456789abcdef"[(ver >> i) & 0xF]);
    bb_putc('\n');
  } else {
    bb_puts("COV PINMUX OK\n");
  }
  tx_bit(1);  tx_bit(1);                                                  // last stop bit out
  R32(P_MUX) = 0;
  R32(G_DIR) = 0;
  R32(G_EN)  = 0;
  return (int)fail;
}
