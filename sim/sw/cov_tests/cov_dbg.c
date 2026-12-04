// Coverage program 3: the debug module. The program spins until the debugger writes 0xD0 to FLAG. The test bench
// (croc_coverage/cov_dbg.sv, +dbg_test) halts the core, reads and writes registers, steps, uses the system bus, and
// writes FLAG through the program buffer. Prints "COV DBG OK" and returns 0, or "COV DBG FAIL" and returns 1.
// The watchdog (obi_wdt) runs with a 1 ms timeout and the spin loop kicks it: the halts of the test last longer, so
// the test passes only if the watchdog stops while the core is halted (debug_halted).
// Author: Nicolás Villegas - Universidad de los Andes, Chile
#include "cov_common.h"

#define FLAG 0x10000700u                                              // cov_dbg.sv Flag
#define WDT  0x03007000u

int main(void) {
  uint32_t n = 0;
  R32(FLAG) = 0;
  uart_setup(0x03);
  R32(WDT + 0x04) = 20000;                                            // LOAD: 1 ms at 20 MHz
  R32(WDT + 0x00) = 1;                                                // EN
  while (R32(FLAG) != 0xD0 && n < 50000000u) { n++; R32(WDT + 0x08) = 0x5A5AA5A5u; }
  R32(WDT + 0x00) = 0;
  if (R32(FLAG) == 0xD0) { puts_("COV DBG OK\n"); flush_(); return 0; }
  puts_("COV DBG FAIL\n"); flush_();
  return 1;
}
