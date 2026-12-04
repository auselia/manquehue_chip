// UART RX data ready interrupt against the 16550 behaviour, polled (MIE off, the line is read in mip).
// The test bench sends 4 bytes at +uart_rx_at and 4 more at +uart_rx_at2 (cov_stim.sv), 8N1 at 115200 baud.
// A 16550 in FIFO mode raises "received data available" (IIR id 0x4) when the received bytes (holding register and
// FIFO) reach the trigger level, and holds it until the bytes are read below the level.
//   case 1, trigger level 1: after the first byte, IIR must be 0xC4 and mip.17 (the UART line) must be 1.
//   case 2, trigger level 4: 300 us after the first byte (4 bytes received, the character timeout not yet due),
//           IIR must be 0xC4 and mip.17 must be 1.
// Prints "COV UARTIRQ OK", or "COV UARTIRQ FAIL" with the IIR and mip values of each case.
// Author: Nicolás Villegas - Universidad de los Andes, Chile
#include "cov_common.h"

#define MIP_UART (1u << 17)

static uint32_t wait_dr(void) {
  for (uint32_t n = 0; n < 4000000; n++)
    if (R8(U_LSR) & 1) return 1;
  return 0;
}

static void wait_cycles(uint32_t c) {
  uint32_t t = CSR_READ(mcycle);
  while (CSR_READ(mcycle) - t < c) {}
}

static void drain(uint32_t n) {
  while (n) {
    if (!wait_dr()) return;
    (void)R8(U_RBR);
    n--;
  }
}

int main(void) {
  uint32_t r[4];
  uart_setup(0x03);                       // 8N1, FIFOs on, trigger level 1
  R8(U_IER) = 0x01;                       // received data available only
  CSR_CLEAR(mstatus, 1u << 3);
  CSR_SET(mie, MIP_UART);

  // case 1: trigger level 1
  wait_dr();
  r[0] = R8(U_IIR);
  r[1] = CSR_READ(mip) & MIP_UART;
  drain(4);
  wait_cycles(20000);                     // the character timeout of the last byte goes away when it is read

  // case 2: trigger level 4
  R8(U_FCR) = 0x47;
  wait_dr();
  wait_cycles(6000);                      // 300 us at 20 MHz: 4 bytes are in, the timeout is due at about 600 us
  r[2] = R8(U_IIR);
  r[3] = CSR_READ(mip) & MIP_UART;
  drain(4);
  R8(U_IER) = 0;

  uint32_t ok = (r[0] & 0xF) == 0x4 && r[1] && (r[2] & 0xF) == 0x4 && r[3];
  puts_(ok ? "COV UARTIRQ OK " : "COV UARTIRQ FAIL ");
  for (int i = 0; i < 4; i++) { puthex(r[i]); putc_(' '); }
  putc_('\n');
  flush_();
  return ok ? 0 : 1;
}
