// Copyright 2024 ETH Zurich and University of Bologna.
// Solderpad Hardware License, Version 0.51, see LICENSE for details.
// SPDX-License-Identifier: SHL-0.51
//
// Authors:
// - Philippe Sauter <phsauter@iis.ee.ethz.ch>

module croc_soc import croc_pkg::*; #(
  parameter int unsigned GpioCount = 7
) (
  input  logic clk_i,
  input  logic rst_ni,
  input  logic ref_clk_i,
  input  logic testmode_i,
  output logic status_o,

  input  logic jtag_tck_i,
  input  logic jtag_tdi_i,
  output logic jtag_tdo_o,
  input  logic jtag_tms_i,
  input  logic jtag_trst_ni,

  input  logic uart_rx_i,
  output logic uart_tx_o,

  // I2C host, open drain: *_oe_o = 1 pulls the line low (pad A tied to 0), pull-ups on the board
  input  logic i2c_scl_i,
  output logic i2c_scl_oe_o,
  input  logic i2c_sda_i,
  output logic i2c_sda_oe_o,

  output logic       qspi_clk_o,
  output logic [3:0] qspi_sd_o,
  input  logic [3:0] qspi_sd_i,
  output logic [3:0] qspi_sd_en_o,
  output logic [2:0] qspi_csn_o,

  // SPI block (docs/spi_adc_spec.md section 3): ADS7057 ADC and SX1276 radio on one shared bus
  output logic spi_sck_o,      // ADC: forwarded system clock, idles high. Radio: its SCLK while it owns the bus
  output logic spi_sd_o,       // radio MOSI
  input  logic spi_sd_i,       // ADC SDO and radio MISO
  output logic spi_cs0_o,      // ADC chip select, active low
  output logic spi_cs1_o,      // radio chip select, active low
  input  logic afe_irq_i,      // window comparator of the AFE board (WAKE_N), active low
  input  logic rf_dio0_i,      // radio interrupt (TxDone, RxDone)
  output logic rf_rstn_o,      // radio reset, active low

  input  logic [GpioCount-1:0] gpio_i,       // Input from GPIO pins
  output logic [GpioCount-1:0] gpio_o,       // Output to GPIO pins
  output logic [GpioCount-1:0] gpio_out_en_o // Output enable signal; 0 -> input, 1 -> output
);

  logic synced_rst_n;
  // The user domain resets with the core on a debug-module reset (ndmreset, OpenOCD "reset"), as croc_domain does.
  // Without it a JTAG reset left the user blocks running: the ADC reader in a triggered capture lost its OBI write
  // and stayed stuck (ZedBoard, 9 Nov 2026). ndmreset comes from a flop of the debug module on clk_i, so the release
  // is synchronous. In test mode the reset stays the pin-controlled synced_rst_n (scan).
  logic ndmreset, user_rst_n;
  assign user_rst_n = synced_rst_n & (testmode_i | ~ndmreset);

  rstgen i_rstgen (
    .clk_i,
    .rst_ni,
    .test_mode_i ( testmode_i ),
    .rst_no      ( synced_rst_n ),
    .init_no     ()
  );

// Connection between Croc_domain and User_domain: User Sbr, Croc Mgr
sbr_obi_req_t user_sbr_obi_req;
sbr_obi_rsp_t user_sbr_obi_rsp;

// Connection between Croc_domain and User_domain: Croc Sbr, User Mgr
mgr_obi_req_t user_mgr_obi_req;
mgr_obi_rsp_t user_mgr_obi_rsp;

localparam int unsigned NumExternalIrqs = 4;
logic [NumExternalIrqs-1:0] interrupts;
logic [      GpioCount-1:0] gpio_in_sync;

// Pin mux (rtl/obi_pinctrl/obi_pinctrl.sv has the table). The GPIO block has GpioCount + 12 GPIOs: 0 .. GpioCount-1
// are the GPIO pads, GpioCount + k is dedicated pin k when PINMUX bit k is 1. The pads keep their direction
// (chip_top): an output pin is a GPIO output, an input pin a GPIO input, an I2C pin an open-drain GPIO.
// A muxed output pin is high while its GPIO is not an enabled output (GPIO EN and DIR): the safe idle level of all
// of them (TX, chip selects and rf_rstn idle high), so the pin does not glitch low when PINMUX is set first.
// The GPIO block reads a pin only when it is an enabled input, as for the GPIO pads.
// PWM channel i (i < 4) drives GPIO pad i when it is enabled.
localparam int unsigned NumMuxPins = 12;
localparam int unsigned GpioInt    = GpioCount + NumMuxPins;
localparam int unsigned G          = GpioCount;
logic [GpioInt-1:0]    gp_i, gp_o, gp_oe, gp_sync;
logic [NumMuxPins-1:0] pinmux, pinmux_q;
// test mode: every pin to its peripheral (the PINMUX flops are in the scan chain and toggle while it shifts)
assign pinmux = pinmux_q & {NumMuxPins{~testmode_i}};
logic [3:0]            pwm, pwm_en;
logic per_uart_rx, per_uart_tx, per_scl_i, per_scl_oe, per_sda_i, per_sda_oe;

// value of muxed output pin k: the GPIO output when it is an enabled output, else high
logic [NumMuxPins-1:0] mux_out;
for (genvar k = 0; k < NumMuxPins; k++) begin : gen_mux_out
  assign mux_out[k] = gp_oe[G+k] ? gp_o[G+k] : 1'b1;
end

// GPIO pads, with the PWM on pads 0 to 3
for (genvar i = 0; i < GpioCount; i++) begin : gen_gpio_pad
  if (i < 4) begin : gen_pwm
    assign gpio_o[i]        = pwm_en[i] ? pwm[i] : gp_o[i];
    assign gpio_out_en_o[i] = pwm_en[i] | gp_oe[i];
  end else begin : gen_plain
    assign gpio_o[i]        = gp_o[i];
    assign gpio_out_en_o[i] = gp_oe[i];
  end
  assign gp_i[i] = gpio_i[i];
end
assign gpio_in_sync = gp_sync[GpioCount-1:0];

// k = 0 uart_tx (out), 1 uart_rx (in)
assign uart_tx_o     = pinmux[0] ? mux_out[0] : per_uart_tx;
assign gp_i[G+0]     = uart_tx_o;
assign per_uart_rx   = pinmux[1] ? 1'b1 : uart_rx_i;
assign gp_i[G+1]     = uart_rx_i;
// k = 2 i2c_scl, 3 i2c_sda (open drain: the pad pulls low when oe is 1)
assign i2c_scl_oe_o  = pinmux[2] ? (gp_oe[G+2] & ~gp_o[G+2]) : per_scl_oe;
assign per_scl_i     = pinmux[2] ? 1'b1 : i2c_scl_i;
assign gp_i[G+2]     = i2c_scl_i;
assign i2c_sda_oe_o  = pinmux[3] ? (gp_oe[G+3] & ~gp_o[G+3]) : per_sda_oe;
assign per_sda_i     = pinmux[3] ? 1'b1 : i2c_sda_i;
assign gp_i[G+3]     = i2c_sda_i;

croc_domain #(
  .GpioCount       ( GpioInt         ),
  .NumExternalIrqs ( NumExternalIrqs )
) i_croc (
  .clk_i,
  .rst_ni ( synced_rst_n ),
  .ref_clk_i,
  .testmode_i,

  .jtag_tck_i,
  .jtag_tdi_i,
  .jtag_tdo_o,
  .jtag_tms_i,
  .jtag_trst_ni,

  .uart_rx_i     ( per_uart_rx ),
  .uart_tx_o     ( per_uart_tx ),

  .i2c_scl_i     ( per_scl_i   ),
  .i2c_scl_oe_o  ( per_scl_oe  ),
  .i2c_sda_i     ( per_sda_i   ),
  .i2c_sda_oe_o  ( per_sda_oe  ),

  .gpio_i        ( gp_i  ),
  .gpio_o        ( gp_o  ),
  .gpio_out_en_o ( gp_oe ),

  .gpio_in_sync_o ( gp_sync ),

  .user_sbr_obi_req_o  ( user_sbr_obi_req ),
  .user_sbr_obi_rsp_i  ( user_sbr_obi_rsp ),

  .user_mgr_obi_req_i  ( user_mgr_obi_req ),
  .user_mgr_obi_rsp_o  ( user_mgr_obi_rsp ),

  .interrupts_i ( interrupts ),
  .core_busy_o  ( status_o   ),
  .ndmreset_o   ( ndmreset   ),
  .pinmux_o     ( pinmux_q   ),
  .pwm_o        ( pwm        ),
  .pwm_en_o     ( pwm_en     )
);

obi_spi_pkg::spi_pads_out_t spi_pads_out;
obi_spi_pkg::spi_pads_in_t  spi_pads_in;

// k = 4 spi_sck, 5 spi_sd_o, 7 spi_cs0, 8 spi_cs1, 9 rf_rstn (out); 6 spi_sd_i, 10 rf_dio0, 11 afe_irq (in)
// spi_sck_o carries the forwarded ADC clock (adc_sclk in the SDC): a clock mux cell, as in adc_rdr
tc_clk_mux2 i_sck_pinmux (
  .clk0_i    ( spi_pads_out.sck ),
  .clk1_i    ( mux_out[4]       ),
  .clk_sel_i ( pinmux[4]        ),
  .clk_o     ( spi_sck_o        )
);
assign spi_sd_o    = pinmux[5] ? mux_out[5] : spi_pads_out.sd_o;
assign spi_cs0_o   = pinmux[7] ? mux_out[7] : spi_pads_out.cs0_n;
assign spi_cs1_o   = pinmux[8] ? mux_out[8] : spi_pads_out.cs1_n;
assign rf_rstn_o   = pinmux[9] ? mux_out[9] : spi_pads_out.rf_rstn;
assign gp_i[G+4]   = spi_sck_o;
assign gp_i[G+5]   = spi_sd_o;
assign gp_i[G+6]   = spi_sd_i;
assign gp_i[G+7]   = spi_cs0_o;
assign gp_i[G+8]   = spi_cs1_o;
assign gp_i[G+9]   = rf_rstn_o;
assign gp_i[G+10]  = rf_dio0_i;
assign gp_i[G+11]  = afe_irq_i;
assign spi_pads_in = '{
  sd_i:      pinmux[6]  ? 1'b0 : spi_sd_i,
  afe_irq_n: pinmux[11] ? 1'b1 : afe_irq_i,
  rf_dio0:   pinmux[10] ? 1'b0 : rf_dio0_i
};

user_domain #(
  .GpioCount       ( GpioCount       ),
  .NumExternalIrqs ( NumExternalIrqs )
) i_user (
  .clk_i,
  .rst_ni ( user_rst_n ),
  .ref_clk_i,
  .testmode_i,

  .user_sbr_obi_req_i ( user_sbr_obi_req ),
  .user_sbr_obi_rsp_o ( user_sbr_obi_rsp ),

  .user_mgr_obi_req_o ( user_mgr_obi_req ),
  .user_mgr_obi_rsp_i ( user_mgr_obi_rsp ),

  .gpio_in_sync_i ( gpio_in_sync ),
  .interrupts_o   ( interrupts   ),

  .qspi_clk_o  ( qspi_clk_o  ),
  .qspi_sd_o   ( qspi_sd_o   ),
  .qspi_sd_i   ( qspi_sd_i   ),
  .qspi_sd_en_o ( qspi_sd_en_o ),
  .qspi_csn_o   ( qspi_csn_o   ),

  .spi_pads_o   ( spi_pads_out ),
  .spi_pads_i   ( spi_pads_in  )
);

endmodule
