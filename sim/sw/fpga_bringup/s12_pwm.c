// Step 12, PWM through the jumpers JA8-JA9 (pads 0-1) and JA10-JD8 (pads 2-3) of the v1.2 bench.
// croc measures each channel on the partner pad (an input): the period from 8 rising edges (mcycle) and the duty
// from samples over the same 8 periods. PERIOD 96, PRESCALE 99: 9700 clocks per period.
//   1 ch0 duty 24 on pad 0 (read on 1), ch2 duty 72 on pad 2 (read on 3)
//   2 ch1 duty 48 on pad 1 (read on 0), ch3 duty 24 inverted on pad 3 (read on 2): 73 of 97
//   3 half bridge: ch0 high side (POL 1, low = on) in [5, 40), ch2 low side in [45, 92): never both on
// Then two phases for the logic analyzer (scripts/fpga/bench/ad2_pwm.py, AD2 DIO 2 on JA8, DIO 3 on JA10), about
// 1 kHz (PRESCALE = CLK_HZ / 97000 - 1): phase A 10 s, ch0 duty 24 and ch2 duty 72; phase B 10 s, the half bridge
// of check 3. The UART prints "PWM A" and "PWM B" at the start of each phase.
// Expect "STEP12 OK". FAIL bits: 0 period (+-2 %), 1 to 4 duty of ch0 to ch3 (+-3 of 97), 5 both bridge gates on,
// 6 an edge never came
#include "bringup.h"
#include "pinctrl.h"

#define G_EN  0x080
#define G_IN  0x100
#define PER   96u
#define PRE   99u
#define T_PER ((PRE + 1u) * (PER + 1u))

// shift and add, shift and subtract: the libgcc of this toolchain does not link with rv32ic (no multiplier in croc)
static uint32_t umul(uint32_t a, uint32_t b) { uint32_t r = 0; for (; b; b >>= 1, a <<= 1) if (b & 1u) r += a; return r; }
static uint32_t udiv(uint32_t n, uint32_t d) {
    uint32_t q = 0, r = 0;
    for (int i = 31; i >= 0; i--) { r = (r << 1) | ((n >> i) & 1u); if (r >= d) { r -= d; q |= 1u << i; } }
    return q;
}

// period (clocks, from 8 rising edges) and duty (of 97) of the signal on pad p
static uint32_t meas_duty;
static uint32_t measure(uint32_t p) {
    uint32_t t0 = mcycle(), n = 0, ones = 0, edges = 0, last = (GPIO(G_IN) >> p) & 1u, ts = 0, te = 0;
    while (edges < 9u) {
        uint32_t v = (GPIO(G_IN) >> p) & 1u;
        if (v && !last) { if (edges == 0) ts = mcycle(); else te = mcycle(); edges++; }
        if (edges >= 1u) { n++; ones += v; }
        last = v;
        if (mcycle() - t0 > 30u * T_PER) { fail |= 1u << 6; meas_duty = 0; return 0; }
    }
    meas_duty = n ? udiv(umul(ones, 97u) + (n >> 1), n) : 0;
    return (te - ts) / 8u;
}
static int near(uint32_t v, uint32_t want, uint32_t tol) { return v + tol >= want && v <= want + tol; }

static void meas_pair(uint32_t pa, uint32_t pb, int bit_a, int bit_b, uint32_t da, uint32_t db) {
    uint32_t ta = measure(pa), ma = meas_duty, tb = measure(pb), mb = meas_duty;
    kv("period", ta); kv("duty", ma); kv("period", tb); kv("duty", mb);
    check(0, near(ta, T_PER, T_PER / 50u) && near(tb, T_PER, T_PER / 50u), "period");
    check(bit_a, near(ma, da, 3), "duty");
    check(bit_b, near(mb, db, 3), "duty");
}

int main() {
    fail = 0;                                              // .bss is not cleared by the SRAM crt0: no stale value
    uart_init();
    put("STEP12 PWM\n");
    pinmux_set(0);
    pwm_stop();
    pwm_set_period(PER);
    GPIO(G_EN) = 0xFu;                                     // all four pads readable (inputs where the PWM is off)

    // 1 ch0 and ch2
    pwm_set_channel(0, 0, 24);
    pwm_set_channel(2, 0, 72);
    pwm_start(PRE, 0x5u, 0);
    meas_pair(1, 3, 1, 3, 24, 72);
    pwm_stop();

    // 2 ch1 and ch3 (inverted)
    pwm_set_channel(1, 0, 48);
    pwm_set_channel(3, 0, 24);
    pwm_start(PRE, 0xAu, 0x8u);
    meas_pair(0, 2, 2, 4, 48, 73);
    pwm_stop();

    // 3 half bridge on ch0 (high side, low = on) and ch2 (low side, high = on): never pad 1 low with pad 3 high
    pwm_set_channel(0, 5, 40);
    pwm_set_channel(2, 45, 92);
    pwm_start(PRE, 0x5u, 0x1u);
    uint32_t both = 0, t0 = mcycle();
    while (mcycle() - t0 < 20u * T_PER) {
        uint32_t v = GPIO(G_IN);
        if (!(v & 2u) && (v & 8u)) both++;
    }
    pwm_stop();
    kv("both on", both);
    check(5, both == 0, "bridge overlap");

    // phases for the logic analyzer, about 1 kHz
    const uint16_t pre = (uint16_t)(CLK_HZ / 97000u - 1u);
    put("PWM A\n");
    pwm_set_channel(0, 0, 24);
    pwm_set_channel(2, 0, 72);
    pwm_start(pre, 0x5u, 0);
    wait_cycles(10u * CLK_HZ);
    pwm_stop();
    put("PWM B\n");
    pwm_set_channel(0, 5, 40);
    pwm_set_channel(2, 45, 92);
    pwm_start(pre, 0x5u, 0x1u);
    wait_cycles(10u * CLK_HZ);
    pwm_stop();
    GPIO(G_EN) = 0;
    return finish("STEP12");
}
