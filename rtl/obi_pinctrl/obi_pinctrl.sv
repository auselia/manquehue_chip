// Copyright 2026 Universidad de los Andes, Chile.
// SPDX-License-Identifier: SHL-0.51
//
// Pin control of croc: the pin mux of the dedicated pins and a 4-channel PWM, at 0x0300_6000
// (croc_pkg PeriphPinctrl). croc_soc.sv applies the mux and the PWM outputs to the pins.
// Author: Nicolás Villegas - Universidad de los Andes, Chile
//
// Pin mux: GPIO 0 to 6 are the 7 GPIO pads. GPIO 7 to 18 are the 12 dedicated pins below. When PINMUX bit k is 1,
// pin k belongs to GPIO 7 + k, and its peripheral sees the idle level of the pin. The pads of the dedicated pins
// keep their direction (chip_top), so a pin works as a GPIO in that direction only:
//   k  GPIO  pin        pad          as a GPIO
//   0   7    uart_tx    output       output (the GPIO output enable is ignored)
//   1   8    uart_rx    input        input (UART RX sees 1)
//   2   9    i2c_scl    open drain   open drain: the pin is low when the GPIO output is enabled and 0
//   3  10    i2c_sda    open drain   open drain, as SCL
//   4  11    spi_sck    output       none: PINMUX bit 4 is 0 (PinmuxMask). SCK carries the forwarded ADC clock, so
//                                    it gets no mux. For a bit-banged SPI, drive SCK from a GPIO pad (0 to 6).
//   5  12    spi_sd_o   output       output (MOSI)
//   6  13    spi_sd_i   input        input (MISO, the ADC reader and the radio master see 0)
//   7  14    spi_cs0    output       output (ADC chip select)
//   8  15    spi_cs1    output       output (radio chip select)
//   9  16    rf_rstn    output       output
//  10  17    rf_dio0    input        input (the radio master sees 0)
//  11  18    afe_irq    input        input (the ADC reader sees 1, WAKE_N inactive)
// An output pin is high while its GPIO is not an enabled output (GPIO EN and DIR = 1): set PINMUX at any time,
// the pin does not glitch low. The GPIO block reads a pin only when it is an enabled input (GPIO EN = 1, DIR = 0).
// Note: the dedicated peripheral keeps running while its pin is a GPIO (it only sees the idle input level).
//
// PWM: a counter of PRESCALE + 1 clocks per step counts 0 .. PERIOD. Channel i is 1 while START_i <= counter <
// DUTY_i, else 0 (START_i = 0, the reset value: 1 from the start of the period; DUTY_i <= START_i: always 0;
// START_i = 0 and DUTY_i > PERIOD: always 1), inverted when POL_i is 1. New PERIOD, START and DUTY values are taken
// at the end of a period (no glitch). When EN_i is 1 the channel drives GPIO pad i (i = 0 to 3) and its output
// enable, in place of the GPIO block.
// START gives phase-shifted channels, and two channels with a dead time between them, for example the gates of a
// half bridge (high side on in [T, D), low side on in [D + T, PERIOD + 1 - T) wrapping to the next period's T).
//
// Register map (byte offsets):
//   0x00 PINMUX     RW  [11:0] 1: pin k is GPIO 7 + k (a bit that is 0 in PinmuxMask reads 0 and cannot be set)
//   0x04 PWM_CTRL   RW  [3:0] EN (channel on pad i) [7:4] POL [8] RUN (counter runs) [31:16] PRESCALE
//   0x08 PWM_PERIOD RW  [15:0] PERIOD (last counter value)
//   0x0C PWM_DUTY0  RW  [15:0]
//   0x10 PWM_DUTY1  RW  [15:0]
//   0x14 PWM_DUTY2  RW  [15:0]
//   0x18 PWM_DUTY3  RW  [15:0]
//   0x1C PWM_COUNT  RO  [15:0] counter
//   0x20 PWM_START0 RW  [15:0]
//   0x24 PWM_START1 RW  [15:0]
//   0x28 PWM_START2 RW  [15:0]
//   0x2C PWM_START3 RW  [15:0]
// Another offset: OBI error. Byte strobes are honoured.

module obi_pinctrl #(
  parameter type obi_req_t = logic,
  parameter type obi_rsp_t = logic,
  parameter int unsigned NumPins = 12,
  // PINMUX bits that can be set (croc: all but bit 4, spi_sck)
  parameter logic [NumPins-1:0] PinmuxMask = '1,
  parameter int unsigned NumPwm  = 4
) (
  input  logic               clk_i,
  input  logic               rst_ni,
  input  obi_req_t           obi_req_i,
  output obi_rsp_t           obi_rsp_o,
  output logic [NumPins-1:0] pinmux_o,
  output logic [NumPwm-1:0]  pwm_o,
  output logic [NumPwm-1:0]  pwm_en_o
);

  localparam int unsigned AddrWidth = 6;
  localparam logic [AddrWidth-1:0] RegPinmux = 6'h00, RegCtrl = 6'h04, RegPeriod = 6'h08, RegDuty0 = 6'h0C,
                                   RegCount  = 6'h1C, RegStart0 = 6'h20;

  logic [NumPins-1:0]      pinmux_q;
  logic [NumPwm-1:0]       en_q, pol_q;
  logic                    run_q;
  logic [15:0]             prescale_q, pre_cnt_q;
  logic [15:0]             period_q, period_act_q, count_q;
  logic [NumPwm-1:0][15:0] duty_q, duty_act_q, start_q, start_act_q;
  logic [NumPwm-1:0]       pwm_q;

  // OBI: always granted, response in the next cycle
  logic        rvalid_q, err_q, err_d;
  logic [31:0] rdata_q, rdata_d;
  logic [$bits(obi_rsp_o.r.rid)-1:0] aid_q;
  logic [31:0] be_mask, wmerge_src, wdata;
  logic [AddrWidth-1:0] addr;
  logic        wr, rd;

  assign addr = {obi_req_i.a.addr[AddrWidth-1:2], 2'b00};
  assign wr   = obi_req_i.req & obi_req_i.a.we;
  assign rd   = obi_req_i.req & ~obi_req_i.a.we;
  for (genvar i = 0; i < 4; i++) begin : gen_be
    assign be_mask[8*i +: 8] = {8{obi_req_i.a.be[i]}};
  end

  always_comb begin
    obi_rsp_o         = '0;
    obi_rsp_o.gnt     = 1'b1;
    obi_rsp_o.rvalid  = rvalid_q;
    obi_rsp_o.r.err   = err_q;
    obi_rsp_o.r.rid   = aid_q;
    obi_rsp_o.r.rdata = rdata_q;
  end

  // register value at addr, for reads and for the byte-strobe merge of writes
  logic addr_ok;
  always_comb begin
    rdata_d = '0;
    addr_ok = 1'b1;
    unique case (addr)
      RegPinmux: rdata_d = 32'(pinmux_q);
      RegCtrl:   rdata_d = {prescale_q, 7'b0, run_q, 4'(pol_q), 4'(en_q)};
      RegPeriod: rdata_d = {16'b0, period_q};
      RegCount:  rdata_d = {16'b0, count_q};
      default: begin
        if (addr >= RegDuty0 && addr < RegDuty0 + 6'(4 * NumPwm))
          rdata_d = {16'b0, duty_q[(addr - RegDuty0) >> 2]};
        else if (addr >= RegStart0 && addr < RegStart0 + 6'(4 * NumPwm))
          rdata_d = {16'b0, start_q[(addr - RegStart0) >> 2]};
        else addr_ok = 1'b0;
      end
    endcase
  end
  assign wmerge_src = rdata_d;
  assign wdata      = (wmerge_src & ~be_mask) | (obi_req_i.a.wdata & be_mask);
  assign err_d      = obi_req_i.req & (~addr_ok | (wr & addr == RegCount));

  // PWM counter: a step every PRESCALE + 1 clocks, 0 .. PERIOD, new PERIOD and DUTY values at the wrap
  logic step, wrap;
  assign step = run_q & (pre_cnt_q == prescale_q);
  assign wrap = step & (count_q >= period_act_q);

  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      pinmux_q   <= '0;  en_q <= '0;  pol_q <= '0;  run_q <= 1'b0;  prescale_q <= '0;  pre_cnt_q <= '0;
      period_q   <= 16'hFFFF;  period_act_q <= 16'hFFFF;  count_q <= '0;  duty_q <= '0;  duty_act_q <= '0;
      start_q    <= '0;  start_act_q <= '0;
      pwm_q      <= '0;
      rvalid_q   <= 1'b0;  err_q <= 1'b0;  rdata_q <= '0;  aid_q <= '0;
    end else begin
      rvalid_q <= obi_req_i.req;
      err_q    <= err_d;
      rdata_q  <= rd ? (addr_ok ? rdata_d : 32'hBADCAB1E) : '0;
      aid_q    <= obi_req_i.a.aid;

      if (wr && addr_ok) begin
        unique case (addr)
          RegPinmux: pinmux_q <= wdata[NumPins-1:0] & PinmuxMask;
          RegCtrl: begin
            en_q <= wdata[NumPwm-1:0];  pol_q <= wdata[4 +: NumPwm];  run_q <= wdata[8];  prescale_q <= wdata[31:16];
          end
          RegPeriod: period_q <= wdata[15:0];
          RegCount:  ;
          default: begin
            if (addr < RegStart0) duty_q[(addr - RegDuty0) >> 2]   <= wdata[15:0];
            else                  start_q[(addr - RegStart0) >> 2] <= wdata[15:0];
          end
        endcase
      end

      if (!run_q) begin
        pre_cnt_q    <= '0;
        count_q      <= '0;
        period_act_q <= period_q;
        duty_act_q   <= duty_q;
        start_act_q  <= start_q;
      end else begin
        pre_cnt_q <= step ? '0 : pre_cnt_q + 16'd1;
        if (wrap) begin
          count_q      <= '0;
          period_act_q <= period_q;
          duty_act_q   <= duty_q;
          start_act_q  <= start_q;
        end else if (step) begin
          count_q <= count_q + 16'd1;
        end
      end
      for (int i = 0; i < NumPwm; i++) pwm_q[i] <= run_q & (count_q >= start_act_q[i]) & (count_q < duty_act_q[i]);
    end
  end

  assign pinmux_o = pinmux_q;
  assign pwm_o    = pwm_q ^ pol_q;
  assign pwm_en_o = en_q;

endmodule
