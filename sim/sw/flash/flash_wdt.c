// Watchdog (obi_wdt, 0x0300_7000), from the QSPI flash: a watchdog reset restarts the core in the bootrom, which
// boots the flash image again. Without a flash image the bootrom would wait for the debugger.
//   run 1 (STATUS.WDT_RESET = 0): COUNT counts down, kicks keep the chip alive for 5 x LOAD, a wrong key does not
//         kick, LOCK keeps EN and LOAD, then no more kicks: the watchdog resets the chip
//   run 2 (STATUS.WDT_RESET = 1): EN and LOCK are 0 after the reset, STATUS clears on a write of 1
// Prints "WDT ARMED" in run 1, then "WDT OK" (returns 0) or "WDT FAIL <mask>" in run 2.
// Author: Nicolás Villegas - Universidad de los Andes, Chile
#include <stdint.h>
#include "uart.h"

#define R32(a) (*(volatile uint32_t *)(a))
#define WDT       0x03007000u
#define W_CTRL    (WDT + 0x00)
#define W_LOAD    (WDT + 0x04)
#define W_KICK    (WDT + 0x08)
#define W_COUNT   (WDT + 0x0C)
#define W_STATUS  (WDT + 0x10)
#define KEY       0x5A5AA5A5u
#define LOAD      60000u                                     // 3 ms at 20 MHz: the UART line fits

static uint32_t mcycle(void) { uint32_t v; asm volatile("csrr %0, mcycle" : "=r"(v)); return v; }
static void wait_cycles(uint32_t c) { uint32_t t = mcycle(); while (mcycle() - t < c) {} }
static void puts_uart(const char *s) { while (*s) uart_write((uint8_t)*s++); }
static void puthex(uint32_t v) { for (int i = 28; i >= 0; i -= 4) uart_write("0123456789abcdef"[(v >> i) & 0xF]); }

int main() {
  uint32_t fail = 0;
  uart_init();

  if (R32(W_STATUS) & 1u) {
    // run 2: after the watchdog reset
    if (R32(W_CTRL) != 0) fail |= 1u << 4;
    R32(W_STATUS) = 1;
    if (R32(W_STATUS) & 1u) fail |= 1u << 5;
    puts_uart(fail ? "WDT FAIL " : "WDT OK\n");
    if (fail) { puthex(fail); uart_write('\n'); }
    uart_write_flush();
    return (int)fail;
  }

  // run 1
  R32(W_LOAD) = LOAD;
  R32(W_CTRL) = 1;                                           // EN: COUNT starts from LOAD
  uint32_t c0 = R32(W_COUNT);
  wait_cycles(1000);
  uint32_t c1 = R32(W_COUNT);
  if (!(c1 < c0 && c0 <= LOAD)) fail |= 1u << 0;
  for (int i = 0; i < 10; i++) {                             // 10 x 0.5 LOAD: alive only through the kicks
    wait_cycles(LOAD / 2);
    R32(W_KICK) = KEY;
  }
  R32(W_KICK) = 0x12345678u;                                 // wrong key: no reload
  if (R32(W_COUNT) > LOAD - 10) fail |= 1u << 1;
  R32(W_KICK) = KEY;
  R32(W_CTRL) = 3;                                           // EN and LOCK
  R32(W_CTRL) = 0;                                           // locked: no effect
  R32(W_LOAD) = 0xFFFFFFFFu;                                 // locked: no effect
  if (R32(W_CTRL) != 3 || R32(W_LOAD) != LOAD) fail |= 1u << 2;
  if (fail) {
    puts_uart("WDT FAIL ");  puthex(fail);  uart_write('\n');
    uart_write_flush();
    return (int)fail;
  }
  puts_uart("WDT ARMED\n");
  uart_write_flush();
  wait_cycles(2000);                                         // the last stop bit
  R32(W_KICK) = KEY;                                         // a full LOAD from here
  wait_cycles(4 * LOAD);                                     // the reset comes within LOAD clocks
  puts_uart("WDT FAIL no reset\n");
  uart_write_flush();
  return 8;
}
