// Coverage program 1: the peripherals and interrupts that no other test reaches.
//   1 obi_timer: count, compare, expired, autoreset, overflow, and its interrupt (fast IRQ 16)
//   2 CLINT: software interrupt (msip) and timer interrupt (mtimecmp against mtime)
//   3 UART RX: bytes sent by the test bench (cov_stim.sv, 8E1, from +uart_rx_at) received through the RX interrupt
//     (fast IRQ 17), then loopback in 5, 6, 7, 8 bits, two stop bits, odd, even and stick parity, scratch register
//   4 GPIO: rising-edge interrupt on gpio4, fed by gpio0 through the test bench loopback (fast IRQ 18)
//   5 soc_ctrl: info, boot address, boot mode, SRAM delay written and restored
//   6 radio reset pin (RF_PINS bit 0): asserted and released
// Prints "COV PERIPH OK" or "COV PERIPH FAIL <mask>" and returns the mask (0: the test bench says SUCCESS).
// Author: Nicolás Villegas - Universidad de los Andes, Chile
#include "cov_common.h"

static volatile uint32_t irq_seen;           // bit n: interrupt id n taken
static volatile uint32_t rx_buf[8];
static volatile uint32_t rx_n;

void croc_interrupt_handler(uint32_t id) {
  irq_seen |= 1u << id;
  switch (id) {
    case 3:  R32(CLINT) = 0; break;                                     // msip off
    case 7:  R32(CLINT + 0x4004) = 0xFFFFFFFFu; R32(CLINT + 0x4000) = 0xFFFFFFFFu; break;
    case 16: R32(TIMER + 0x08) = 0; R32(TIMER + 0x0C) = 3; break;        // timer: disable, clear status (write 1 to clear)
    case 17: while (R8(U_LSR) & 1) { uint32_t b = R8(U_RBR); if (rx_n < 8) rx_buf[rx_n] = b; rx_n++; } break;
    case 18: (void)R32(GPIO + 0x300); break;                            // status, clear on read
    default: break;
  }
}

static int wait_bit(volatile uint32_t *v, uint32_t m, uint32_t n) {
  while (n--) if (*v & m) return 1;
  return 0;
}

int main(void) {
  uint32_t fail = 0;
  irq_seen = 0; rx_n = 0;                                              // crt0 does not clear .bss
  uart_setup(0x03);                                                 // 8N1, as the VIP sends (tb_croc_pkg UartParityEna = 0)
  // RX interrupt on early: the test bench starts sending at +uart_rx_at
  // FIFO mode, trigger level 1: the RX data ready interrupt holds until the byte is read (obi_uart_rx counts the RHR
  // byte since 2026-12-04, see cov_uartirq.c).
  R8(U_IER) = 0x01;
  CSR_SET(mie, (1u << 17) | (1u << 16) | (1u << 18) | (1u << 7) | (1u << 3));
  CSR_SET(mstatus, 1u << 3);

  // 1 obi_timer
  R32(TIMER + 0x00) = 0;
  R32(TIMER + 0x04) = 200;
  R32(TIMER + 0x08) = 0x3;                                             // enable, autoreset
  if (!wait_bit(&irq_seen, 1u << 16, 20000)) fail |= 1u << 0;
  R32(TIMER + 0x04) = 0xFFFFFFFFu;                                     // overflow: compare first (it zeroes count),
  R32(TIMER + 0x00) = 0xFFFFFF00u;                                     // then count near the top
  CSR_CLEAR(mie, 1u << 16);
  R32(TIMER + 0x08) = 0x1;
  spin(400);
  if (!(R32(TIMER + 0x0C) & 0x2)) fail |= 1u << 0;
  R32(TIMER + 0x08) = 0;
  R32(TIMER + 0x0C) = 3;                                               // write 1 to clear
  if (R32(TIMER + 0x0C) & 0x3) fail |= 1u << 0;
  uint32_t f_timer = fail;

  // 2 CLINT software and timer interrupts
  R32(CLINT) = 1;
  if (!wait_bit(&irq_seen, 1u << 3, 1000)) fail |= 1u << 1;
  uint32_t t = R32(CLINT + 0xBFF8);
  R32(CLINT + 0x4004) = 0;
  R32(CLINT + 0x4000) = t + 3;                                         // 3 ticks of the 32 kHz reference
  if (!wait_bit(&irq_seen, 1u << 7, 200000)) fail |= 1u << 1;
  uint32_t f_clint = fail;

  // 3 UART RX from the test bench: 4 bytes
  for (uint32_t n = 0; n < 2000000 && rx_n < 4; n++) {}
  if (rx_n < 4 || rx_buf[0] != 0x55 || rx_buf[1] != 0xA5 || rx_buf[2] != 0x0F || rx_buf[3] != 0xC3) fail |= 1u << 2;
  if (!(irq_seen & (1u << 17))) fail |= 1u << 2;
  R8(U_IER) = 0;
  R8(U_SCR) = 0x5A;
  if (R8(U_SCR) != 0) fail |= 1u << 6;                                // scratch not implemented: reads 0 (obi_uart_pkg)
  // loopback: every word length, stop bits and parity mode
  static const uint8_t lcrs[] = {0x00, 0x01, 0x02, 0x03, 0x07, 0x0B, 0x1B, 0x2B, 0x3B};
  flush_();
  for (unsigned i = 0; i < sizeof lcrs; i++) {
    uint8_t mask = (uint8_t)((1u << (5 + (lcrs[i] & 3))) - 1);
    R8(U_LCR) = lcrs[i];
    R8(U_FCR) = 0x07;
    R8(U_MCR) = 0x10;                                                   // loopback
    R8(U_THR) = 0xA6;
    uint32_t n = 0;
    while (!(R8(U_LSR) & 1) && n++ < 20000) {}
    if ((R8(U_RBR) & mask) != (0xA6 & mask)) fail |= 1u << (8 + i);
    R8(U_MCR) = 0x00;
  }
  (void)R8(U_IIR);
  uart_setup(0x03);
  puts_("timer "); puthex(f_timer); puts_(" clint "); puthex(f_clint); puts_(" uart "); puthex(fail); putc_('\n');

  // 4 GPIO interrupt: gpio0 out, gpio4 in (loopback in the test bench), rising edge
  R32(GPIO + 0x080) = 0x11;                                            // enable pins 0 and 4
  R32(GPIO + 0x000) = 0x01;                                            // pin 0 output
  R32(GPIO + 0x180) = 0x00;
  R32(GPIO + 0x380) = 0x10;                                            // rising edge
  R32(GPIO + 0x280) = 0x10;
  R32(GPIO + 0x180) = 0x01;
  if (!wait_bit(&irq_seen, 1u << 18, 5000)) fail |= 1u << 3;
  if (!(R32(GPIO + 0x100) & 0x10)) fail |= 1u << 3;
  R32(GPIO + 0x200) = 0x01;                                            // toggle back
  R32(GPIO + 0x280) = 0;
  R32(GPIO + 0x000) = 0;
  R32(GPIO + 0x080) = 0;

  // 5 soc_ctrl: read the info register, write and restore the writable ones
  uint32_t info = R32(SOCCTRL + 0x14);
  if (info == 0 || info == 0xFFFFFFFFu) fail |= 1u << 4;
  uint32_t ba = R32(SOCCTRL + 0x00), bm = R32(SOCCTRL + 0x0C), sd = R32(SOCCTRL + 0x10);
  R32(SOCCTRL + 0x00) = 0x10000080u;
  if (R32(SOCCTRL + 0x00) != 0x10000080u) fail |= 1u << 4;
  R32(SOCCTRL + 0x00) = ba;
  R32(SOCCTRL + 0x0C) = bm ^ 1u; (void)R32(SOCCTRL + 0x0C); R32(SOCCTRL + 0x0C) = bm;
  R32(SOCCTRL + 0x10) = sd;
  (void)R32(SOCCTRL + 0x04);

  // 6 radio reset pin: RF_PINS[0], reset value 0
  R32(SPIBLK + 0x18) = 1;
  if (!(R32(SPIBLK + 0x18) & 1)) fail |= 1u << 5;
  R32(SPIBLK + 0x18) = 0;
  spin(20);
  R32(SPIBLK + 0x18) = 1;

  CSR_CLEAR(mstatus, 1u << 3);
  if (fail) { puts_("COV PERIPH FAIL "); puthex(fail); putc_('\n'); }
  else puts_("COV PERIPH OK\n");
  flush_();
  return (int)fail;
}
