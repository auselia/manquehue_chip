// Diagnostic of the UART RX part of cov_periph: the RX interrupt, with IIR and LSR logged per interrupt.
// The test bench (cov_stim, +uart_rx_at) sends 0x55 0xA5 0x0F 0xC3 in 8E1. Prints the log afterwards in 8N1.
#include "cov_common.h"

static volatile uint32_t n_irq, n_log, rx_n;
static volatile uint32_t lg[24];
static volatile uint32_t rx[8];

void croc_interrupt_handler(uint32_t id) {
  n_irq++;
  uint32_t iir = R8(U_IIR), lsr = R8(U_LSR);
  if (n_log < 24) lg[n_log++] = (id << 16) | (iir << 8) | lsr;
  while (R8(U_LSR) & 1) { uint32_t b = R8(U_RBR); if (rx_n < 8) rx[rx_n] = b; rx_n++; }
  if (n_irq > 200) { R8(U_IER) = 0; }                                  // stop a storm
}

int main(void) {
  n_irq = 0; n_log = 0; rx_n = 0;
  uart_setup(0x03);
  R8(U_IER) = 0x01;
  CSR_SET(mie, 1u << 17);
  CSR_SET(mstatus, 1u << 3);
  for (uint32_t n = 0; n < 300000 && rx_n < 4; n++) {}
  spin(3000);
  CSR_CLEAR(mstatus, 1u << 3);
  R8(U_IER) = 0;
  uart_setup(0x03);
  puts_("irqs "); puthex(n_irq); puts_(" rx_n "); puthex(rx_n); putc_('\n');
  for (uint32_t i = 0; i < rx_n && i < 8; i++) { puthex(rx[i]); putc_(' '); }
  putc_('\n');
  for (uint32_t i = 0; i < n_log; i++) { puthex(lg[i]); putc_('\n'); }
  flush_();
  return 0;
}
