# croc_soc limits

Operating limits of croc_soc as built in run `croc_soc_20261205_141319` (commit `c26a621`). Software and board
designs must stay inside them.

## Clocks

| Clock | Limit | Note |
|---|---|---|
| `clk_i` | 55 ns period (18.2 MHz) at all corners | Sign-off period. Setup slack at the slow corner: +3.28 ns |
| `clk_i` at 20 MHz (50 ns) | typical and fast corners only | The software and testbenches use 20 MHz. At the slow corner 20 MHz is not signed off |
| `jtag_tck_i` | 100 ns period (10 MHz) | |
| `spi_sck_o` (ADC SCLK) | `clk_i`, inverted | The forwarded ADC clock. The radio SCLK on the same pin is 10 MHz at most |

## Pins

- **SCK has no pin mux.** PINMUX bit 4 always reads 0, and GPIO 11 always reads 0. For a second SPI device, use
  `rf_spi` with `NO_CS` and drive its chip select from a GPIO (for example GPIO 15, with PINMUX bit 8).
- **The other 11 dedicated pins** can be GPIOs (GPIO 7 to 18, PINMUX bit k for GPIO 7 + k). The pad keeps its
  direction: an output pin is an output GPIO only, an input pin is an input GPIO only. I2C SCL and SDA are open drain.
- **PWM:** 4 channels, on GPIO pads 0 to 3 only. 16-bit counter. f_pwm = f_clk / ((PRESCALE + 1) * (PERIOD + 1)).
- **Byte writes:** the core ignores byte strobes. Write peripheral registers only as 32-bit words.

## Watchdog

- Timeout: 1 to 2^32 - 1 clocks (about 214 s at 20 MHz). Reset value 0x0100_0000 (0.84 s at 20 MHz).
- The reset lasts 16 clocks and does not reset the debug module or the watchdog status.
- No watchdog reset in test mode (`testmode_i = 1`) or while the debugger halts the core.

## Waivers

| Item | Value | Limit | Why it is accepted |
|---|---|---|---|
| `pad_scan_en_i` in the chip | fanout 33, 0.69 pF | 0.5 pF | Test-only pin. It changes only between scan shift and capture, at the scan clock. Scan STA passes. Waived 2026-12-07 |
| Chip STA design-rule warnings | 302 | 0 | Timing is clean (worst +0.08 ns). The chip STA summary reports WARN for any DRV |
| DRC NW.2b_5V_ | 12 | 0 | Inside the PDK SRAM macro |
