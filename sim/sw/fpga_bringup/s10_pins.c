// Step 10, v1.2 pins: the 7 GPIO pads and the pin mux of the dedicated pins, through the jumper wires of the v1.2
// bench (README.md, section 9): JA8-JA9 (GPIO 0-1), JA10-JD8 (GPIO 2-3), JB1-JB2 (UART TX-RX), JB4-JB7 (MOSI-MISO),
// JD7-JD9 (ADC CS-ADC SDO), JB8-JB10 (radio CS-DIO0), JB9-JD4 (radio reset-WAKE_N). SW0, SW1, SW2 = on, off, on.
// No radio and no AFE board. The I2C lines are free, or have a module with pull-ups.
// The GPIO block reads a pin only when it is an enabled input, so each check drives one pin and reads its partner.
// Expect "STEP10 OK". FAIL bits: 0 GPIO pads 0 to 3, 1 GPIO edge interrupt status, 2 switches (GPIO 4 to 6),
// 3 PINMUX register, 4 UART pins, 5 MOSI, MISO and the ADC CS, 6 radio CS and DIO0, 7 radio reset and WAKE_N,
// 8 I2C pins (released lines read 1, SCL low leaves SDA high)
#include "bringup.h"

#ifndef SW_EXPECT
#define SW_EXPECT 0x5u                                     // SW0 on, SW1 off, SW2 on
#endif
#define PMUX   (*(volatile uint32_t *)0x03006000u)
#define G_DIR  0x000
#define G_EN   0x080
#define G_IN   0x100
#define G_OUT  0x180
#define G_IEN  0x280
#define G_IST  0x300
#define G_EDGE 0x380
#define BIT(n) (1u << (n))

static uint32_t rd(uint32_t p) { wait_cycles(20); return (GPIO(G_IN) >> p) & 1u; }   // 2 sync stages

// pin o drives pin i: high, low, then high again (the idle level of TX, the chip selects and the radio reset)
static int pair(uint32_t o, uint32_t i) {
    GPIO(G_OUT) = BIT(o);
    GPIO(G_DIR) = BIT(o);
    GPIO(G_EN)  = BIT(o) | BIT(i);
    uint32_t h = rd(i);
    GPIO(G_OUT) = 0;
    uint32_t l = rd(i);
    GPIO(G_OUT) = BIT(o);
    wait_cycles(20);
    GPIO(G_EN)  = 0;
    GPIO(G_DIR) = 0;
    return h == 1u && l == 0u;
}

int main() {
    fail = 0;                                              // .bss is not cleared by the SRAM crt0: no stale value
    uart_init();
    put("STEP10 pins\n");
    uart_write_flush();

    // 0 GPIO pads, both directions
    check(0, pair(0, 1) && pair(1, 0) && pair(2, 3) && pair(3, 2), "GPIO 0-1, 2-3");

    // 1 edge interrupt status on pad 1 (rising), then on pad 3 (falling). Status only: MIE is off
    GPIO(G_OUT) = 0;
    GPIO(G_DIR) = BIT(0) | BIT(2);
    GPIO(G_EN)  = 0xFu;
    GPIO(G_EDGE) = BIT(1);
    GPIO(G_IEN)  = BIT(1) | BIT(3);
    wait_cycles(20);
    (void)GPIO(G_IST);
    GPIO(G_OUT) = BIT(0) | BIT(2);                         // rising on 1 and 3: only 1 counts
    wait_cycles(20);
    uint32_t s1 = GPIO(G_IST), s2 = GPIO(G_IST);           // cleared on read
    GPIO(G_OUT) = BIT(0);                                  // falling on 3
    wait_cycles(20);
    uint32_t s3 = GPIO(G_IST);
    GPIO(G_IEN) = 0; GPIO(G_EN) = 0; GPIO(G_DIR) = 0; GPIO(G_OUT) = 0;
    check(1, (s1 & 0xFu) == BIT(1) && (s2 & 0xFu) == 0 && (s3 & 0xFu) == BIT(3), "edge status");

    // 2 switches
    GPIO(G_EN) = 0x70u;
    uint32_t sw = (rd(4) | (rd(5) << 1) | (rd(6) << 2));
    GPIO(G_EN) = 0;
    kv("switches", sw);
    check(2, sw == SW_EXPECT, "switches");

    // 3 PINMUX: all bits but 4 (SCK). The UART line must be out first: PINMUX bit 0 takes the TX pin
    uart_write_flush();
    PMUX = 0xFFFu;
    uint32_t m = PMUX;
    check(3, m == 0xFEFu, "PINMUX");

    // 4 to 7 the dedicated pins as GPIO 7 + k (PINMUX is 0xFEF from here)
    check(4, pair(7, 8), "TX-RX");
    // MOSI (12) to MISO (13) while the ADC CS (14) is high. ADC CS low: the board MISO is the ADC SDO, wired to CS
    GPIO(G_OUT) = BIT(14) | BIT(12);
    GPIO(G_DIR) = BIT(14) | BIT(12);
    GPIO(G_EN)  = BIT(14) | BIT(12) | BIT(13);
    uint32_t a = rd(13);
    GPIO(G_OUT) = BIT(14);
    uint32_t b = rd(13);
    GPIO(G_OUT) = BIT(12);
    uint32_t c = rd(13);
    GPIO(G_OUT) = BIT(14);
    wait_cycles(20);
    GPIO(G_EN) = 0; GPIO(G_DIR) = 0;
    check(5, a == 1u && b == 0u && c == 0u, "MOSI-MISO, ADC CS");
    check(6, pair(15, 17), "radio CS-DIO0");
    check(7, pair(16, 18), "radio reset-WAKE_N");

    // 8 I2C as open-drain GPIOs: released lines read 1, SCL pulled low leaves SDA at 1
    GPIO(G_OUT) = 0;
    GPIO(G_EN)  = BIT(9) | BIT(10);
    uint32_t r = rd(9) & rd(10);
    GPIO(G_DIR) = BIT(9);                                  // SCL low (open drain: DIR 1, OUT 0)
    uint32_t q = rd(10);
    GPIO(G_DIR) = 0;
    uint32_t t = rd(9);
    GPIO(G_EN) = 0;
    check(8, r == 1u && q == 1u && t == 1u, "I2C pins");

    PMUX = 0;
    wait_cycles(20000u);                                   // TX idle 1 ms (fixed: also in the short simulation
                                                           // build), so the receiver finds the next start bit
    return finish("STEP10");
}
