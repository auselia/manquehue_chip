// Step 14, I2C host on JD2 (SCL) and JD3 (SDA) with a common 3.3 V module of an Arduino kit, from the flash.
// At 100 kHz and at 400 kHz: a bus scan (0x08 to 0x77, an address byte each), then a check of each known device:
//   0x68 MPU-6050/6500/9250: WHO_AM_I (0x75) is 0x68, 0x70, 0x71 or 0x73. Else a DS1307/DS3231 clock: the seconds
//        register (0x00, BCD) counts on after 1.2 s (the DS1307 oscillator must run: CH bit 0)
//   0x76, 0x77 BMP280/BME280/BMP180: chip ID (0xD0) is 0x58, 0x60 or 0x55
//   0x50 24C02 EEPROM (and the EEPROM of a DS3231 module at 0x57, 24C32): 4 bytes written at 0xF0 (0x0FF0 for 0x57)
//        and read back (the old content is put back)
//   0x38 AHT20/AHT21 humidity sensor: one measurement, not busy, calibrated, humidity 1 to 99 %, temperature 0 to
//        50 C (raw values printed: RH = raw * 100 / 2^20 %, T = raw * 200 / 2^20 - 50 C)
//   0x20 to 0x27, 0x39 to 0x3F PCF8574 (LCD backpack): port written 0xF7 and 0xFF, read back (the backlight blinks)
//   0x3C, 0x3D SSD1306 OLED: display on, all pixels on for 1 s, then off (ACK checks only)
//   0x23, 0x5C BH1750 light sensor: power on, one 2-byte reading
//   other addresses: the ACK only
// Prints each address found and the result of its check. Expect "STEP14 OK". FAIL bits: 0 no device found,
// 1 a device check failed at 100 kHz, 2 at 400 kHz, 3 a device found at one speed and not at the other,
// 4 the scan found an address that answers everything (SDA stuck low)
#include "bringup.h"
#include "config.h"
#include "i2c.h"

static uint8_t found[2][16];                               // bit map of 128 addresses per speed

static int ack(uint8_t a) { return i2c_write(a, 0, 0) == I2C_OK; }
static int rd_reg(uint8_t a, uint8_t r, uint8_t *d, uint32_t n) { return i2c_read_reg(a, r, d, n) == I2C_OK; }
static int wr_reg(uint8_t a, uint8_t r, uint8_t v) { return i2c_write_reg(a, r, &v, 1) == I2C_OK; }

static int eeprom(uint8_t a) {
    int wide = (a == 0x57);                                // 24C32: 2 address bytes
    uint8_t addr[2] = {wide ? 0x0F : 0xF0, 0xF0}, old[4], back[4];
    const uint8_t pat[4] = {0xC5, 0x3A, 0x5C, 0xA3};
    uint8_t w[6];
    uint32_t na = wide ? 2u : 1u;
    // read the old content: address, then a read
    if (i2c_write(a, addr, na) != I2C_OK || i2c_read(a, old, 4) != I2C_OK) return 0;
    for (uint32_t i = 0; i < na; i++) w[i] = addr[i];
    for (uint32_t i = 0; i < 4; i++) w[na + i] = pat[i];
    if (i2c_write(a, w, na + 4) != I2C_OK) return 0;
    wait_cycles(CLK_HZ / 100);                             // write cycle, 10 ms
    if (i2c_write(a, addr, na) != I2C_OK || i2c_read(a, back, 4) != I2C_OK) return 0;
    for (uint32_t i = 0; i < 4; i++) w[na + i] = old[i];
    i2c_write(a, w, na + 4);
    wait_cycles(CLK_HZ / 100);
    for (int i = 0; i < 4; i++) if (back[i] != pat[i]) return 0;
    return 1;
}

static int bcd_sec(uint8_t v) { return ((v >> 4) & 7) * 10 + (v & 15); }

// check of the device at a; prints a short name
static int device(uint8_t a) {
    uint8_t d[2] = {0, 0};
    if (a == 0x68) {
        if (rd_reg(a, 0x75, d, 1) && (d[0] == 0x68 || d[0] == 0x70 || d[0] == 0x71 || d[0] == 0x73)) {
            put(" MPU-6xxx/9250 WHO_AM_I "); put_hex(d[0]); return 1;
        }
        put(" RTC seconds ");
        if (!rd_reg(a, 0x00, d, 1)) return 0;
        if (d[0] & 0x80) wr_reg(a, 0x00, d[0] & 0x7F);    // DS1307: start the oscillator
        rd_reg(a, 0x00, d, 1);
        wait_cycles(CLK_HZ + CLK_HZ / 5);
        if (!rd_reg(a, 0x00, d + 1, 1)) return 0;
        put_hex(((uint32_t)d[0] << 8) | d[1]);
        return bcd_sec(d[1]) != bcd_sec(d[0]);
    }
    if (a == 0x76 || a == 0x77) {
        put(" BMP/BME chip ID ");
        if (!rd_reg(a, 0xD0, d, 1)) return 0;
        put_hex(d[0]);
        return d[0] == 0x58 || d[0] == 0x60 || d[0] == 0x55;
    }
    if (a == 0x50 || a == 0x57) { put(" EEPROM write/read"); return eeprom(a); }
    if (a == 0x38) {
        put(" AHT20 RH, T raw ");
        uint8_t st = 0, m[7] = {0};
        if (i2c_read(a, &st, 1) != I2C_OK) return 0;
        if (!(st & 0x08)) {                                // not calibrated: initialize
            const uint8_t init[3] = {0xBE, 0x08, 0x00};
            i2c_write(a, init, 3);
            wait_cycles(CLK_HZ / 100);
        }
        const uint8_t trig[3] = {0xAC, 0x33, 0x00};
        if (i2c_write(a, trig, 3) != I2C_OK) return 0;
        wait_cycles(CLK_HZ / 10);                          // 100 ms (80 ms typical)
        if (i2c_read(a, m, 7) != I2C_OK) return 0;
        uint32_t rh = ((uint32_t)m[1] << 12) | ((uint32_t)m[2] << 4) | (m[3] >> 4);
        uint32_t t  = ((uint32_t)(m[3] & 0x0F) << 16) | ((uint32_t)m[4] << 8) | m[5];
        put_hex(rh); put(" "); put_hex(t);
        return !(m[0] & 0x80) && (m[0] & 0x08) && rh > 10486u && rh < 1038090u && t > 262144u && t < 524288u;
    }
    if ((a >= 0x20 && a <= 0x27) || (a >= 0x39 && a <= 0x3F)) {
        put(" PCF8574 port ");
        uint8_t v = 0xF7, r1 = 0, r2 = 0;
        int ok = 1;
        for (int k = 0; k < 3; k++) {
            v = 0xF7; ok &= i2c_write(a, &v, 1) == I2C_OK && i2c_read(a, &r1, 1) == I2C_OK;
            wait_cycles(CLK_HZ / 5);
            v = 0xFF; ok &= i2c_write(a, &v, 1) == I2C_OK && i2c_read(a, &r2, 1) == I2C_OK;
            wait_cycles(CLK_HZ / 5);
        }
        put_hex(((uint32_t)r1 << 8) | r2);
        return ok && (r1 & 0x08) == 0 && (r2 & 0x08) != 0;  // P3 (backlight) follows the write
    }
    if (a == 0x3C || a == 0x3D) {
        put(" SSD1306 all pixels on 1 s");
        uint8_t on[4] = {0x00, 0x8D, 0x14, 0xAF};          // charge pump on, display on
        uint8_t all[2] = {0x00, 0xA5}, off[3] = {0x00, 0xA4, 0xAE};
        int ok = i2c_write(a, on, 4) == I2C_OK && i2c_write(a, all, 2) == I2C_OK;
        wait_cycles(CLK_HZ);
        return ok && i2c_write(a, off, 3) == I2C_OK;
    }
    if (a == 0x23 || a == 0x5C) {
        put(" BH1750 lux count ");
        uint8_t c = 0x01; int ok = i2c_write(a, &c, 1) == I2C_OK;     // power on
        c = 0x20; ok &= i2c_write(a, &c, 1) == I2C_OK;               // one-time H-resolution mode
        wait_cycles(CLK_HZ / 5);
        ok &= i2c_read(a, d, 2) == I2C_OK;
        put_hex(((uint32_t)d[0] << 8) | d[1]);
        return ok;
    }
    put(" (ACK only)");
    return 1;
}

static void run(int s, uint32_t hz_presc, const char *name) {
    i2c_init_prescaler(hz_presc);
    put(name); put("\n");
    uint32_t n = 0;
    for (uint8_t a = 0x08; a < 0x78; a++)
        if (ack(a)) { found[s][a >> 3] |= (uint8_t)(1u << (a & 7)); n++; }
    kv("devices", n);
    if (n > 100) { fail |= 1u << 4; return; }
    for (uint8_t a = 0x08; a < 0x78; a++) {
        if (!(found[s][a >> 3] & (1u << (a & 7)))) continue;
        put("  "); put_hex(a);
        int ok = device(a);
        put(ok ? " ok\n" : " FAIL\n");
        if (!ok) fail |= 1u << (1 + s);
    }
}

int main() {
    fail = 0;
    uart_init();
    put("STEP14 I2C\n");
    run(0, I2C_PRESCALER(100000), "100 kHz");
    run(1, I2C_PRESCALER(400000), "400 kHz");
    uint32_t any = 0, diff = 0;
    for (int i = 0; i < 16; i++) { any |= found[0][i]; diff |= found[0][i] ^ found[1][i]; }
    check(0, any != 0, "no device");
    check(3, diff == 0, "scan differs");
    return finish("STEP14");
}
