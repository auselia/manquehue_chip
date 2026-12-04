// Copyright 2026 Universidad de los Andes, Chile.
// SPDX-License-Identifier: SHL-0.51
//
// Watchdog of croc, at 0x0300_7000 (croc_pkg PeriphWdt).
// Author: Nicolás Villegas - Universidad de los Andes, Chile
//
// When EN is 1, COUNT counts down by 1 every clock. Software writes the key 0x5A5A_A5A5 to KICK to load COUNT with
// LOAD again. If COUNT reaches 0, the watchdog holds rst_o for 16 clocks: croc_domain resets everything except the
// debug module and this block (the core boots again from the bootrom). After rst_o, EN and LOCK are 0, and
// STATUS.WDT_RESET is 1. STATUS.WDT_RESET is cleared by a write of 1 or by the power-on reset only.
// LOCK: once set, EN, LOAD and LOCK cannot change until a reset (the watchdog reset included), so code that runs
// away cannot stop the watchdog.
// The watchdog stops while the debugger halts the core (debug_halted_i), so a breakpoint does not reset the chip.
// rst_ni must be the power-on reset (not the system reset that rst_o makes), or STATUS would be lost.
//
// Register map (byte offsets):
//   0x00 CTRL   RW    [0] EN [1] LOCK (write 1 only)
//   0x04 LOAD   RW    timeout in clock cycles (reset 0x0100_0000: 0.84 s at 20 MHz)
//   0x08 KICK   WO    0x5A5A_A5A5: COUNT = LOAD. Another value has no effect. Reads 0
//   0x0C COUNT  RO    clocks left
//   0x10 STATUS R/W1C [0] WDT_RESET: the last reset came from the watchdog
// Another offset: OBI error. Write CTRL, LOAD and KICK as full words.

module obi_wdt #(
  parameter type obi_req_t = logic,
  parameter type obi_rsp_t = logic
) (
  input  logic     clk_i,
  input  logic     rst_ni,
  input  logic     debug_halted_i,
  input  obi_req_t obi_req_i,
  output obi_rsp_t obi_rsp_o,
  output logic     rst_o
);

  localparam int unsigned AddrWidth = 5;
  localparam logic [AddrWidth-1:0] RegCtrl = 5'h00, RegLoad = 5'h04, RegKick = 5'h08, RegCount = 5'h0C,
                                   RegStatus = 5'h10;
  localparam logic [31:0] Key = 32'h5A5A_A5A5;

  logic        en_q, lock_q, status_q;
  logic [31:0] load_q, count_q;
  logic [3:0]  rst_cnt_q;
  logic        rst_q;

  logic        rvalid_q, err_q, err_d;
  logic [31:0] rdata_q, rdata_d;
  logic [$bits(obi_rsp_o.r.rid)-1:0] aid_q;
  logic [AddrWidth-1:0] addr;
  logic        wr, rd, addr_ok;

  assign addr = {obi_req_i.a.addr[AddrWidth-1:2], 2'b00};
  assign wr   = obi_req_i.req & obi_req_i.a.we;
  assign rd   = obi_req_i.req & ~obi_req_i.a.we;

  always_comb begin
    obi_rsp_o         = '0;
    obi_rsp_o.gnt     = 1'b1;
    obi_rsp_o.rvalid  = rvalid_q;
    obi_rsp_o.r.err   = err_q;
    obi_rsp_o.r.rid   = aid_q;
    obi_rsp_o.r.rdata = rdata_q;
  end

  always_comb begin
    rdata_d = '0;
    addr_ok = 1'b1;
    unique case (addr)
      RegCtrl:   rdata_d = {30'b0, lock_q, en_q};
      RegLoad:   rdata_d = load_q;
      RegKick:   rdata_d = '0;
      RegCount:  rdata_d = count_q;
      RegStatus: rdata_d = {31'b0, status_q};
      default:   addr_ok = 1'b0;
    endcase
  end
  assign err_d = obi_req_i.req & (~addr_ok | (wr & addr == RegCount));

  logic expire;
  assign expire = en_q & ~rst_q & ~debug_halted_i & (count_q == 32'd0);

  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      en_q <= 1'b0;  lock_q <= 1'b0;  status_q <= 1'b0;  load_q <= 32'h0100_0000;  count_q <= 32'h0100_0000;
      rst_cnt_q <= '0;  rst_q <= 1'b0;
      rvalid_q <= 1'b0;  err_q <= 1'b0;  rdata_q <= '0;  aid_q <= '0;
    end else begin
      rvalid_q <= obi_req_i.req;
      err_q    <= err_d;
      rdata_q  <= rd ? (addr_ok ? rdata_d : 32'hBADCAB1E) : '0;
      aid_q    <= obi_req_i.a.aid;

      if (rst_q) begin
        // the reset pulse: the bus and the core are in reset, no register write can happen
        rst_cnt_q <= rst_cnt_q + 4'd1;
        if (rst_cnt_q == 4'd15) rst_q <= 1'b0;
      end else if (expire) begin
        rst_q    <= 1'b1;  rst_cnt_q <= '0;
        en_q     <= 1'b0;  lock_q    <= 1'b0;  status_q <= 1'b1;  count_q <= load_q;
      end else begin
        if (en_q && !debug_halted_i) count_q <= count_q - 32'd1;
        if (wr) begin
          unique case (addr)
            RegCtrl:   if (!lock_q) begin
                         en_q   <= obi_req_i.a.wdata[0];
                         lock_q <= obi_req_i.a.wdata[1];
                         if (obi_req_i.a.wdata[0] && !en_q) count_q <= load_q;   // starts from LOAD
                       end
            RegLoad:   if (!lock_q) load_q <= obi_req_i.a.wdata;
            RegKick:   if (obi_req_i.a.wdata == Key) count_q <= load_q;
            RegStatus: if (obi_req_i.a.wdata[0]) status_q <= 1'b0;
            default:   ;
          endcase
        end
      end
    end
  end

  assign rst_o = rst_q;

endmodule
