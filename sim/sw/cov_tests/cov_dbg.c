// Coverage program 3: the debug module. The program spins until the debugger writes 0xD0 to FLAG. The test bench
// (croc_coverage/cov_dbg.sv, +dbg_test) halts the core, reads and writes registers, steps, uses the system bus, and
// writes FLAG through the program buffer. Prints "COV DBG OK" and returns 0, or "COV DBG FAIL" and returns 1.
// Author: Nicolás Villegas - Universidad de los Andes, Chile
#include "cov_common.h"

#define FLAG 0x10000700u                                              // cov_dbg.sv Flag

int main(void) {
  uint32_t n = 0;
  R32(FLAG) = 0;
  uart_setup(0x03);
  while (R32(FLAG) != 0xD0 && n < 50000000u) n++;
  if (R32(FLAG) == 0xD0) { puts_("COV DBG OK\n"); flush_(); return 0; }
  puts_("COV DBG FAIL\n"); flush_();
  return 1;
}
