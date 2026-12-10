// Step 15, SPI with a GPIO chip select (docs/limits.md: a second SPI device on rf_spi with NO_CS), from the flash,
// with the SX1262 of the Heltec bridge on JB (wiring of step 8, README.md section 8).
//   1 reset and setup with the hardware CS (sx_init): the sync word register 0x0740 reads 1424
//   2 rf_spi with NO_CS, the radio CS pin as GPIO 15 (PINMUX bit 8): ReadRegister 0x0740 gives 1424
//   3 WriteRegister 0x0740 = 3444 with the GPIO CS, read back with the hardware CS (NO_CS off, PINMUX 0): 3444,
//     then 1424 written back
// Expect "STEP15 OK". FAIL bits: 0 hardware CS read, 1 GPIO CS read, 2 GPIO CS write, 4 BUSY stuck, 5 SPI timeout
#include "bringup.h"
#include "sx1262.h"

#define PMUX  (*(volatile uint32_t *)0x03006000u)
#define G_DIR 0x000
#define G_EN  0x080
#define G_OUT 0x180
#define CS_GPIO (1u << 15)
#define NO_CS   (1u << 20)

static void gpio_cs_xfer(const uint8_t *tx, uint8_t *rx, uint32_t n) {
    sx_wait_busy();
    GPIO(G_OUT) = 0;                                       // CS low
    wait_cycles(CLK_HZ / 10000u);                          // 100 us: the bridge copies the pin
    rf_xfer(tx, rx, n);
    wait_cycles(CLK_HZ / 10000u);
    GPIO(G_OUT) = CS_GPIO;                                 // CS high
}

int main() {
    fail = 0;
    uart_init();
    put("STEP15 GPIO CS\n");
    uint16_t sw = sx_init();
    kv("sync word, hardware CS", sw);
    check(0, sw == 0x1424u, "hardware CS read");

    // GPIO 15 high first, then the pin to the GPIO (no glitch), then NO_CS
    GPIO(G_OUT) = CS_GPIO;
    GPIO(G_DIR) = CS_GPIO;
    GPIO(G_EN)  = CS_GPIO;
    PMUX = 1u << 8;
    SPI(RF_CTRL) = SPI(RF_CTRL) | NO_CS;
    uint8_t tx[6] = {0x1D, 0x07, 0x40, 0, 0, 0}, rx[6] = {0};
    gpio_cs_xfer(tx, rx, 6);
    uint16_t g = (uint16_t)((rx[4] << 8) | rx[5]);
    kv("sync word, GPIO CS", g);
    check(1, g == 0x1424u, "GPIO CS read");

    const uint8_t wr[5] = {0x0D, 0x07, 0x40, 0x34, 0x44};
    gpio_cs_xfer(wr, 0, 5);
    SPI(RF_CTRL) = SPI(RF_CTRL) & ~NO_CS;
    PMUX = 0;
    GPIO(G_EN) = 0; GPIO(G_DIR) = 0;
    uint16_t h = sx_read_reg16(0x0740);
    kv("written by GPIO CS, read by hardware CS", h);
    check(2, h == 0x3444u, "GPIO CS write");
    const uint8_t back[5] = {0x0D, 0x07, 0x40, 0x14, 0x24};
    sx_cmd(back, 0, 5);
    check(4, !(fail & SX_FAIL_BUSY), "BUSY stuck high");
    check(5, !(fail & (1u << 30)), "SPI timeout");
    return finish("STEP15");
}
