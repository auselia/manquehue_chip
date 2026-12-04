// Shared helpers of the coverage programs (cov_periph.c, cov_traps.c): register access, a polled UART writer,
// hex printing and the CSR macros. No library: the programs must fit the 2 KB SRAM with their stack.
// Author: Nicolás Villegas - Universidad de los Andes, Chile
#pragma once
#include <stdint.h>

#define R32(a) (*(volatile uint32_t *)(a))
#define R16(a) (*(volatile uint16_t *)(a))
#define R8(a)  (*(volatile uint8_t *)(a))

#define SOCCTRL 0x03000000u
#define UART    0x03002000u
#define GPIO    0x03005000u
#define TIMER   0x0300A000u
#define CLINT   0x02040000u
#define SPIBLK  0x22000000u
#define QCMD    0x22002000u

// UART 16550 registers (word aligned)
#define U_RBR (UART + 0x00)
#define U_THR (UART + 0x00)
#define U_IER (UART + 0x04)
#define U_IIR (UART + 0x08)
#define U_FCR (UART + 0x08)
#define U_LCR (UART + 0x0C)
#define U_MCR (UART + 0x10)
#define U_LSR (UART + 0x14)
#define U_SCR (UART + 0x1C)
#define U_DLL (UART + 0x00)
#define U_DLM (UART + 0x04)

#define CSR_READ(r)      ({ uint32_t v_; asm volatile("csrr %0, " #r : "=r"(v_)); v_; })
#define CSR_WRITE(r, v)  asm volatile("csrw " #r ", %0" :: "r"(v))
#define CSR_SET(r, v)    asm volatile("csrs " #r ", %0" :: "r"(v))
#define CSR_CLEAR(r, v)  asm volatile("csrc " #r ", %0" :: "r"(v))

// 20 MHz, 115200 baud: divisor 11 (as uart_init of the library)
static inline void uart_setup(uint8_t lcr) {
  R8(U_IER) = 0;
  R8(U_LCR) = 0x80;
  R8(U_DLL) = 11;
  R8(U_DLM) = 0;
  R8(U_LCR) = lcr;
  R8(U_FCR) = 0x07;               // FIFOs on and cleared, 1-byte RX threshold
  R8(U_MCR) = 0x00;
}
static inline void putc_(char c) {
  while (!(R8(U_LSR) & 0x20)) {}
  R8(U_THR) = (uint8_t)c;
}
static inline void puts_(const char *s) { while (*s) putc_(*s++); }
static inline void puthex(uint32_t v) {
  for (int i = 28; i >= 0; i -= 4) putc_("0123456789abcdef"[(v >> i) & 0xF]);
}
static inline void flush_(void) { while ((R8(U_LSR) & 0x60) != 0x60) {} }
static inline void spin(uint32_t n) { for (volatile uint32_t i = 0; i < n; i++) {} }
