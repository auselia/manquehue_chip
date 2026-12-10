// Step 11, UART receive through the JB1-JB2 jumper (TX to RX, v1.2 bench): croc receives what it sends.
//   1 data: 16 bytes 00, 55, AA, FF, 01, 02, 04 ... 80, 7E, 81 sent and received one by one, no error bits in LSR
//   2 interrupt at trigger level 4 (IER bit 0): after 3 bytes IIR has no interrupt (C1), after the 4th "received
//     data available" (C4) and the UART line in mip (bit 17) is 1, after the 4 reads C1 and mip.17 0 again
//   3 character timeout: 1 byte at trigger level 4, then 6 character times: IIR C, the timeout interrupt
// The receiver of the bench (AD2 on JB1) also sees the test bytes. Expect "STEP11 OK". FAIL bits: 0 data, 1 line
// errors, 2 interrupt below the trigger level, 3 no interrupt at the trigger level, 4 interrupt after the reads,
// 5 no character timeout
#include "bringup.h"

#define U(o)   (*(volatile uint32_t *)(0x03002000u + (o)))
#define U_RBR  0x00
#define U_THR  0x00
#define U_IER  0x04
#define U_IIR  0x08
#define U_FCR  0x08
#define U_LSR  0x14
#define MIP_UART (1u << 17)
#define CHAR_CYCLES (CLK_HZ / 11520u)                      // one character (10 bits) at 115200 baud

static uint32_t mip(void) { uint32_t v; __asm__ volatile("csrr %0, mip" : "=r"(v)); return v; }
static void send(uint8_t b) { uart_write(b); uart_write_flush(); wait_cycles(CHAR_CYCLES / 4); }
// empty the receive FIFO (the bytes of the lines printed before)
static void drain(void) { for (int i = 0; i < 64 && (U(U_LSR) & 1u); i++) (void)U(U_RBR); }
// wait up to 2 character times for a received byte
static int wait_dr(void) {
    uint32_t t = mcycle();
    while (!(U(U_LSR) & 1u)) if (mcycle() - t > 2u * CHAR_CYCLES) return 0;
    return 1;
}

int main() {
    fail = 0;                                              // .bss is not cleared by the SRAM crt0: no stale value
    uart_init();
    put("STEP11 UART RX\n");
    uart_write_flush();
    wait_cycles(CHAR_CYCLES);
    U(U_FCR) = 0x07;                                       // FIFOs on and cleared, trigger level 1
    drain();
    (void)U(U_LSR);

    // 1 data
    static const uint8_t pat[16] = {0x00, 0x55, 0xAA, 0xFF, 0x01, 0x02, 0x04, 0x08,
                                    0x10, 0x20, 0x40, 0x80, 0x7E, 0x81, 0x3C, 0xC3};
    uint32_t bad = 0, lsr_err = 0;
    for (int i = 0; i < 16; i++) {
        uart_write(pat[i]);
        int got = wait_dr();
        lsr_err |= U(U_LSR) & 0x1Eu;                       // overrun, parity, framing, break
        if (!got || (U(U_RBR) & 0xFFu) != pat[i]) bad++;
    }
    kv("bad bytes", bad);
    check(0, bad == 0, "data");
    check(1, lsr_err == 0, "line errors");

    // 2 trigger level 4 with the interrupt
    uart_write_flush();
    wait_cycles(2 * CHAR_CYCLES);
    U(U_FCR) = 0x47;                                       // trigger 4, FIFOs cleared
    drain();
    U(U_IER) = 1u;
    for (int i = 0; i < 3; i++) send((uint8_t)(0x30 + i));
    uint32_t iir3 = U(U_IIR) & 0xFFu, mip3 = mip() & MIP_UART;
    send(0x33);
    uint32_t iir4 = U(U_IIR) & 0xFFu, mip4 = mip() & MIP_UART;
    for (int i = 0; i < 4; i++) (void)U(U_RBR);
    uint32_t iir0 = U(U_IIR) & 0xFFu, mip0 = mip() & MIP_UART;
    kv("IIR 3 4 0", (iir3 << 16) | (iir4 << 8) | iir0);
    check(2, iir3 == 0xC1u && mip3 == 0, "below trigger");
    check(3, iir4 == 0xC4u && mip4 != 0, "at trigger");
    check(4, iir0 == 0xC1u && mip0 == 0, "after reads");

    // 3 character timeout, after the printed line is out and drained (it loops back too)
    uart_write_flush();
    wait_cycles(2 * CHAR_CYCLES);
    drain();
    send(0x5A);
    wait_cycles(6 * CHAR_CYCLES);
    uint32_t iirt = U(U_IIR) & 0xFFu;
    (void)U(U_RBR);
    U(U_IER) = 0;
    kv("IIR timeout", iirt);
    check(5, iirt == 0xCCu, "character timeout");

    U(U_FCR) = 0xC7;                                       // as uart_init
    drain();
    return finish("STEP11");
}
