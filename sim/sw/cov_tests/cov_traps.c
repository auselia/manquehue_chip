// Coverage program 2: exceptions and bus errors.
//   1 illegal instruction, ecall, ebreak
//   2 misaligned load and store (CVE2 splits them: the value must be right, or a misaligned exception)
//   3 load and store access faults: crossbar error (0x9000_0000), peripheral error (0x0300_4000), user error
//     (0x2300_0000), the SPI block above its map (0x2200_0200), qspi_cmd above word 8 (0x2200_2024),
//     the iDMA config window (0x0300_B000: iDMA off, error subordinate)
//   4 instruction access fault: a jump to 0x9000_0000
// The exception handler records mcause and mtval, and resumes at the next instruction (mepc + 4), or at resume_pc
// for the fetch fault. Prints "COV TRAPS OK" or "COV TRAPS FAIL <mask>", returns the mask.
// Author: Nicolás Villegas - Universidad de los Andes, Chile
#include "cov_common.h"

static volatile uint32_t last_cause = 0xFFFFFFFFu, last_tval, n_exc;
static volatile uint32_t resume_pc;

void croc_exception_handler(uint32_t cause) {
  last_cause = cause;
  last_tval = CSR_READ(mtval);
  n_exc++;
  if (cause == 1) CSR_WRITE(mepc, resume_pc);                          // fetch fault: back to the caller
  else CSR_WRITE(mepc, CSR_READ(mepc) + 4);                             // rv32i: every instruction is 4 bytes
}

static uint32_t expect(uint32_t cause) {                                // 0 when that cause was taken last
  uint32_t r = (last_cause == cause) ? 0 : 1;
  last_cause = 0xFFFFFFFFu;
  return r;
}

static uint32_t buf[4] = {0x33221100u, 0x77665544u, 0xBBAA9988u, 0xFFEEDDCCu};

int main(void) {
  uint32_t fail = 0;
  n_exc = 0; last_tval = 0;                                             // crt0 does not clear .bss
  uart_setup(0x03);

  // 1 illegal instruction, ecall, ebreak
  asm volatile(".word 0x00000000");
  fail |= expect(2) << 0;
  asm volatile("ecall");
  fail |= expect(11) << 0;
  asm volatile("ebreak");
  fail |= expect(3) << 0;

  // 2 misaligned: either split in hardware (right value, no exception) or a misaligned exception (4 or 6)
  uint32_t before = n_exc;
  volatile uint8_t *b = (volatile uint8_t *)buf;
  uint32_t v = *(volatile uint32_t *)(b + 1);
  if (n_exc == before && v != 0x44332211u) fail |= 1u << 1;
  uint16_t h = *(volatile uint16_t *)(b + 3);
  if (n_exc == before && h != 0x4433u) fail |= 1u << 1;
  *(volatile uint32_t *)(b + 5) = 0xDEADBEEFu;
  if (n_exc == before && (buf[1] != 0xADBEEF44u || (buf[2] & 0xFF) != 0xDEu)) fail |= 1u << 1;
  last_cause = 0xFFFFFFFFu;

  // 3 load (5) and store (7) access faults on every error subordinate
  static const uint32_t bad[] = {0x90000000u, 0x03004000u, 0x23000000u, 0x22000200u, 0x22002024u,
                                 0x0300B000u};                         // iDMA config: iDMA off, error subordinate
  for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    (void)R32(bad[i]);
    if (expect(5)) fail |= 1u << (2 + i);
    R32(bad[i]) = 0x12345678u;
    if (expect(7)) fail |= 1u << (2 + i);
  }

  // 4 instruction access fault: jump to the crossbar error region, the handler resumes at label 1
  asm volatile(
    "la   t0, 1f\n"
    "la   t1, resume_pc\n"
    "sw   t0, 0(t1)\n"
    "li   t2, 0x90000000\n"
    "jr   t2\n"
    "1:\n" ::: "t0", "t1", "t2", "memory");
  if (expect(1)) fail |= 1u << 8;

  if (fail) { puts_("COV TRAPS FAIL "); puthex(fail); putc_('\n'); }
  else puts_("COV TRAPS OK\n");
  flush_();
  return (int)fail;
}
