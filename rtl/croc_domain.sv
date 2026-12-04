// Copyright 2024 ETH Zurich and University of Bologna.
// Solderpad Hardware License, Version 0.51, see LICENSE for details.
// SPDX-License-Identifier: SHL-0.51
//
// Authors:
// - Philippe Sauter <phsauter@iis.ee.ethz.ch>

`include "apb/typedef.svh"

module croc_domain import croc_pkg::*; #(
  parameter int unsigned GpioCount = 16,
  parameter int unsigned NumExternalIrqs = 4
) (
  input  logic      clk_i,
  input  logic      rst_ni,
  input  logic      ref_clk_i,
  input  logic      testmode_i,

  input  logic      jtag_tck_i,
  input  logic      jtag_tdi_i,
  output logic      jtag_tdo_o,
  input  logic      jtag_tms_i,
  input  logic      jtag_trst_ni,

  input  logic      uart_rx_i,
  output logic      uart_tx_o,

  // I2C host (apb_i2c), open drain: *_oe_o = 1 pulls the line low, the pad output is tied to 0
  input  logic      i2c_scl_i,
  output logic      i2c_scl_oe_o,
  input  logic      i2c_sda_i,
  output logic      i2c_sda_oe_o,

  input  logic [GpioCount-1:0] gpio_i,        // Input from GPIO pins
  output logic [GpioCount-1:0] gpio_o,        // Output to GPIO pins
  output logic [GpioCount-1:0] gpio_out_en_o, // Output enable signal; 0 -> input, 1 -> output

  output logic [GpioCount-1:0] gpio_in_sync_o, // synchronized GPIO inputs

  /// User OBI interface
  /// User as subordinate (from core to user module)
  /// Address space 0x2000_0000 - 0x8000_0000
  output sbr_obi_req_t user_sbr_obi_req_o,
  input  sbr_obi_rsp_t user_sbr_obi_rsp_i,

  /// User as manager (from user module to SRAM/peripherals)
  input  mgr_obi_req_t user_mgr_obi_req_i,
  output mgr_obi_rsp_t user_mgr_obi_rsp_o,

  input  logic [NumExternalIrqs-1:0] interrupts_i,
  output logic core_busy_o,
  output logic ndmreset_o,     // debug-module or watchdog system reset, for the user domain

  // pin control (obi_pinctrl): croc_soc applies them to the pins
  output logic [11:0] pinmux_o, // 1: dedicated pin k is GPIO 7 + k
  output logic [3:0]  pwm_o,    // PWM channels
  output logic [3:0]  pwm_en_o  // 1: PWM channel i drives GPIO pad i
);

  // -----------------
  // Control Signals
  // -----------------
  logic sram_impl; // soc_ctrl -> SRAM config signals
  logic debug_req;
  logic fetch_enable;

  // Debug-module-triggered system reset (e.g. OpenOCD `reset halt`).
  // Everything except the debug module and the JTAG DTM resets on this --
  // per the RISC-V debug spec, ndmreset must not be able to reset the very
  // module that controls it, or the debugger loses its own target.
  logic ndmreset;
  logic sys_rst_n;
  // The watchdog (obi_wdt) resets the same as ndmreset. It runs on rst_ni, so its status survives its own reset.
  // In test mode the watchdog cannot reset (scan shifts its flops).
  logic wdt_rst, debug_halted;
  assign sys_rst_n = rst_ni & ~ndmreset & ~(wdt_rst & ~testmode_i);
  assign ndmreset_o = ndmreset | (wdt_rst & ~testmode_i);

  // interrupts (irqs)
  logic clint_timer_irq;
  logic clint_software_irq;
  logic obi_timer_irq;
  logic uart_irq;
  logic gpio_irq;
  logic idma_irq;
  logic i2c_irq;
  logic [15:0] interrupts;
  always_comb begin
    interrupts    = '0;
    interrupts[0] = obi_timer_irq;
    interrupts[1] = uart_irq;
    interrupts[2] = gpio_irq;
    interrupts[3] = idma_irq;
    interrupts[4+:NumExternalIrqs] = interrupts_i;
    interrupts[4+NumExternalIrqs]  = i2c_irq;      // line 8 with 4 external interrupts: RISC-V IRQ 24
  end

  // ----------------------------
  // Manager buses into crossbar
  // ----------------------------

  // Core instr bus
  mgr_obi_req_t core_instr_obi_req;
  mgr_obi_rsp_t core_instr_obi_rsp;
  assign core_instr_obi_req.a.aid = '0;
  assign core_instr_obi_req.a.we = '0;
  assign core_instr_obi_req.a.be = '1;
  assign core_instr_obi_req.a.wdata = '0;
  assign core_instr_obi_req.a.a_optional = '0;

  // Core data bus
  mgr_obi_req_t core_data_obi_req;
  mgr_obi_rsp_t core_data_obi_rsp;
  assign core_data_obi_req.a.aid = '0;
  assign core_data_obi_req.a.a_optional = '0;

  // dbg req bus
  mgr_obi_req_t dbg_req_obi_req;
  mgr_obi_rsp_t dbg_req_obi_rsp;
  assign dbg_req_obi_req.a.aid = '0;
  assign dbg_req_obi_req.a.a_optional = '0;

  mgr_obi_req_t idma_obi_read_req;
  mgr_obi_rsp_t idma_obi_read_rsp;
  mgr_obi_req_t idma_obi_write_req;
  mgr_obi_rsp_t idma_obi_write_rsp;

  // xbar manager buses
  mgr_obi_req_t [NumXbarManagers-1:0] xbar_mgr_obi_req;
  mgr_obi_rsp_t [NumXbarManagers-1:0] xbar_mgr_obi_rsp;

  // split out to individual manager buses
  assign xbar_mgr_obi_req[0] = user_mgr_obi_req_i;
  assign user_mgr_obi_rsp_o  = xbar_mgr_obi_rsp[0];

  assign xbar_mgr_obi_req[1] = dbg_req_obi_req;
  assign dbg_req_obi_rsp     = xbar_mgr_obi_rsp[1];

  assign xbar_mgr_obi_req[2] = core_data_obi_req;
  assign core_data_obi_rsp   = xbar_mgr_obi_rsp[2];

  assign xbar_mgr_obi_req[3] = core_instr_obi_req;
  assign core_instr_obi_rsp  = xbar_mgr_obi_rsp[3];

  // ----------------------------------
  // Subordinate buses out of crossbar
  // ----------------------------------
  // Main xbar subordinate buses, must align with addr map indices!
  sbr_obi_req_t [NumXbarSubordinates-1:0] all_sbr_obi_req;
  sbr_obi_rsp_t [NumXbarSubordinates-1:0] all_sbr_obi_rsp;

  // user bus defined in module port

  // mem bank buses
  sbr_obi_req_t [NumSramBanks-1:0] xbar_mem_bank_obi_req;
  sbr_obi_rsp_t [NumSramBanks-1:0] xbar_mem_bank_obi_rsp;

  // periph bus
  sbr_obi_req_t xbar_periph_obi_req;
  sbr_obi_rsp_t xbar_periph_obi_rsp;

  // error (connected to bus error slave)
  sbr_obi_req_t xbar_error_obi_req;
  sbr_obi_rsp_t xbar_error_obi_rsp;

  assign xbar_error_obi_req          = all_sbr_obi_req[XbarError];
  assign all_sbr_obi_rsp[XbarError]  = xbar_error_obi_rsp;

  assign xbar_periph_obi_req         = all_sbr_obi_req[XbarPeriph];
  assign all_sbr_obi_rsp[XbarPeriph] = xbar_periph_obi_rsp;

  for (genvar i = 0; i < NumSramBanks; i++) begin : gen_xbar_sbr_connect
    assign xbar_mem_bank_obi_req[i]     = all_sbr_obi_req[XbarBank0+i];
    assign all_sbr_obi_rsp[XbarBank0+i] = xbar_mem_bank_obi_rsp[i];
  end

  assign user_sbr_obi_req_o          = all_sbr_obi_req[XbarUser];
  assign all_sbr_obi_rsp[XbarUser]   = user_sbr_obi_rsp_i;


  // -----------------
  // Peripheral buses
  // -----------------
  // array of subordinate buses from peripheral demultiplexer
  sbr_obi_req_t [NumPeriphs-1:0] all_periph_obi_req;
  sbr_obi_rsp_t [NumPeriphs-1:0] all_periph_obi_rsp;

  // Error bus
  sbr_obi_req_t error_obi_req;
  sbr_obi_rsp_t error_obi_rsp;

  // Debug mem bus
  sbr_obi_req_t dbg_mem_obi_req;
  sbr_obi_rsp_t dbg_mem_obi_rsp;

  // SoC control bus
  sbr_obi_req_t soc_ctrl_obi_req;
  sbr_obi_rsp_t soc_ctrl_obi_rsp;

  // UART periph bus
  sbr_obi_req_t uart_obi_req;
  sbr_obi_rsp_t uart_obi_rsp;

  // GPIO periph bus
  sbr_obi_req_t gpio_obi_req;
  sbr_obi_rsp_t gpio_obi_rsp;

  // I2C periph bus
  sbr_obi_req_t i2c_obi_req;
  sbr_obi_rsp_t i2c_obi_rsp;

  // Timer periph bus
  sbr_obi_req_t timer_obi_req;
  sbr_obi_rsp_t timer_obi_rsp;
  sbr_obi_req_t pinctrl_obi_req;
  sbr_obi_rsp_t pinctrl_obi_rsp;
  sbr_obi_req_t wdt_obi_req;
  sbr_obi_rsp_t wdt_obi_rsp;

  // iDMA periph bus
  sbr_obi_req_t idma_obi_cfg_req;
  sbr_obi_rsp_t idma_obi_cfg_rsp;

  // CLINT bus
  sbr_obi_req_t clint_obi_req;
  sbr_obi_rsp_t clint_obi_rsp;

  // Bootrom bus
  sbr_obi_req_t bootrom_obi_req;
  sbr_obi_rsp_t bootrom_obi_rsp;

  // Fanout to individual peripherals
  assign error_obi_req                     = all_periph_obi_req[PeriphError];
  assign all_periph_obi_rsp[PeriphError]   = error_obi_rsp;
  assign dbg_mem_obi_req                   = all_periph_obi_req[PeriphDebug];
  assign all_periph_obi_rsp[PeriphDebug]   = dbg_mem_obi_rsp;
  assign soc_ctrl_obi_req                  = all_periph_obi_req[PeriphSocCtrl];
  assign all_periph_obi_rsp[PeriphSocCtrl] = soc_ctrl_obi_rsp;
  assign uart_obi_req                      = all_periph_obi_req[PeriphUart];
  assign all_periph_obi_rsp[PeriphUart]    = uart_obi_rsp;
  assign gpio_obi_req                      = all_periph_obi_req[PeriphGpio];
  assign all_periph_obi_rsp[PeriphGpio]    = gpio_obi_rsp;
  assign i2c_obi_req                       = all_periph_obi_req[PeriphI2c];
  assign all_periph_obi_rsp[PeriphI2c]     = i2c_obi_rsp;
  assign timer_obi_req                     = all_periph_obi_req[PeriphTimer];
  assign all_periph_obi_rsp[PeriphTimer]   = timer_obi_rsp;
  assign pinctrl_obi_req                   = all_periph_obi_req[PeriphPinctrl];
  assign all_periph_obi_rsp[PeriphPinctrl] = pinctrl_obi_rsp;
  assign wdt_obi_req                       = all_periph_obi_req[PeriphWdt];
  assign all_periph_obi_rsp[PeriphWdt]     = wdt_obi_rsp;
  assign idma_obi_cfg_req                  = all_periph_obi_req[PeriphiDMA];
  assign all_periph_obi_rsp[PeriphiDMA]    = idma_obi_cfg_rsp;
  assign clint_obi_req                     = all_periph_obi_req[PeriphClint];
  assign all_periph_obi_rsp[PeriphClint]   = clint_obi_rsp;
  assign bootrom_obi_req                   = all_periph_obi_req[PeriphBootrom];
  assign all_periph_obi_rsp[PeriphBootrom] = bootrom_obi_rsp;


  // -----------------
  // Core
  // -----------------
  core_wrap #(
  ) i_core_wrap (
    .clk_i,
    .rst_ni ( sys_rst_n ),
    .test_enable_i  ( testmode_i  ),

    .irqs_i         ( interrupts         ),
    .timer_irq_i    ( clint_timer_irq    ),
    .software_irq_i ( clint_software_irq ),

    .boot_addr_i    ( BootromAddr ),

    .instr_req_o    ( core_instr_obi_req.req     ),
    .instr_gnt_i    ( core_instr_obi_rsp.gnt     ),
    .instr_rvalid_i ( core_instr_obi_rsp.rvalid  ),
    .instr_addr_o   ( core_instr_obi_req.a.addr  ),
    .instr_rdata_i  ( core_instr_obi_rsp.r.rdata ),
    .instr_err_i    ( core_instr_obi_rsp.r.err   ),

    .data_req_o     ( core_data_obi_req.req      ),
    .data_gnt_i     ( core_data_obi_rsp.gnt      ),
    .data_rvalid_i  ( core_data_obi_rsp.rvalid   ),
    .data_we_o      ( core_data_obi_req.a.we     ),
    .data_be_o      ( core_data_obi_req.a.be     ),
    .data_addr_o    ( core_data_obi_req.a.addr   ),
    .data_wdata_o   ( core_data_obi_req.a.wdata  ),
    .data_rdata_i   ( core_data_obi_rsp.r.rdata  ),
    .data_err_i     ( core_data_obi_rsp.r.err    ),

    .debug_req_i    ( debug_req    ),
    .fetch_enable_i ( fetch_enable ),
    .core_busy_o    ( core_busy_o  ),
    .debug_halted_o ( debug_halted )
  );

  // -----------------
  // iDMA
  // -----------------
  if (iDMAEnable) begin : gen_dma

    // iDMA
    croc_idma #(
      .ObiMrgCfg        ( MgrObiCfg           ),
      .ObiSbrCfg        ( SbrObiCfg           ),
      .TFLenWidth       ( MgrObiCfg.AddrWidth ),
      .obi_mrg_a_chan_t ( mgr_obi_a_chan_t    ),
      .obi_mrg_r_chan_t ( mgr_obi_r_chan_t    ),
      .obi_mrg_req_t    ( mgr_obi_req_t       ),
      .obi_mrg_rsp_t    ( mgr_obi_rsp_t       ),
      .obi_sbr_req_t    ( sbr_obi_req_t       ),
      .obi_sbr_rsp_t    ( sbr_obi_rsp_t       )
    ) i_croc_idma (
      .clk_i,
      .rst_ni ( sys_rst_n ),
      .obi_cfg_req_i    ( idma_obi_cfg_req    ),
      .obi_cfg_rsp_o    ( idma_obi_cfg_rsp    ),
      .obi_read_req_o   ( idma_obi_read_req   ),
      .obi_read_rsp_i   ( idma_obi_read_rsp   ),
      .obi_write_req_o  ( idma_obi_write_req  ),
      .obi_write_rsp_i  ( idma_obi_write_rsp  ),
      .irq_o            ( idma_irq            ),
      .busy_o           ()
    );

    // IDMA managers going into crossbar
    assign xbar_mgr_obi_req[4] = idma_obi_write_req;
    assign idma_obi_write_rsp  = xbar_mgr_obi_rsp[4];

    assign xbar_mgr_obi_req[5] = idma_obi_read_req;
    assign idma_obi_read_rsp   = xbar_mgr_obi_rsp[5];

  end else begin : gen_no_dma

    // tie-off unused signals
    assign idma_irq = 1'b0;

    // error for config
    obi_err_sbr #(
      .ObiCfg      ( SbrObiCfg     ),
      .obi_req_t   ( sbr_obi_req_t ),
      .obi_rsp_t   ( sbr_obi_rsp_t ),
      .NumMaxTrans ( 1             ),
      .RspData     ( 32'hBADCAB1E  )
    ) i_obi_err_sbr_idma_cfg (
      .clk_i,
      .rst_ni ( sys_rst_n ),
      .testmode_i,
      .obi_req_i  ( idma_obi_cfg_req ),
      .obi_rsp_o  ( idma_obi_cfg_rsp )
    );
  end


  // -----------------
  // Debug Module
  // -----------------

  localparam dm::hartinfo_t HARTINFO = '{
    zero1: '0,
    nscratch: 2,
    zero0: '0,
    dataaccess: 1'b1,
    datasize: dm::DataCount,
    dataaddr: dm::DataAddr
  };
  dm::hartinfo_t [0:0] hartinfo;
  assign hartinfo[0] = HARTINFO;

  logic dmi_rst_n, dmi_req_valid, dmi_req_ready, dmi_resp_valid, dmi_resp_ready;
  dm::dmi_req_t dmi_req;
  dm::dmi_resp_t dmi_resp;

  dmi_jtag #(
    .IdcodeValue ( PulpJtagIdCode )
  ) i_dmi_jtag (
    .clk_i,
    .rst_ni,        // external reset only -- must survive the DM's own ndmreset
    .testmode_i,

    .dmi_rst_no       ( dmi_rst_n      ),
    .dmi_req_o        ( dmi_req        ),
    .dmi_req_valid_o  ( dmi_req_valid  ),
    .dmi_req_ready_i  ( dmi_req_ready  ),

    .dmi_resp_i       ( dmi_resp       ),
    .dmi_resp_ready_o ( dmi_resp_ready ),
    .dmi_resp_valid_i ( dmi_resp_valid ),

    .tck_i            ( jtag_tck_i     ),
    .tms_i            ( jtag_tms_i     ),
    .trst_ni          ( jtag_trst_ni   ),
    .td_i             ( jtag_tdi_i     ),
    .td_o             ( jtag_tdo_o     ),
    .tdo_oe_o         ()
  );

  dm_obi_top #(
    .BusWidth   ( SbrObiCfg.DataWidth ),
    .IdWidth    ( SbrObiCfg.IdWidth   )
  ) i_dm_top (
    .clk_i,
    .rst_ni,        // external reset only -- must survive its own ndmreset_o
    .testmode_i,
    .ndmreset_o         ( ndmreset ),
    .dmactive_o         (),
    .debug_req_o        ( debug_req  ),
    .unavailable_i      ( 1'b0       ),
    .hartinfo_i         ( hartinfo   ),

    .slave_req_i        ( dbg_mem_obi_req.req     ),
    .slave_we_i         ( dbg_mem_obi_req.a.we    ),
    .slave_addr_i       ( dbg_mem_obi_req.a.addr  ),
    .slave_be_i         ( dbg_mem_obi_req.a.be    ),
    .slave_wdata_i      ( dbg_mem_obi_req.a.wdata ),
    .slave_aid_i        ( dbg_mem_obi_req.a.aid   ),
    .slave_gnt_o        ( dbg_mem_obi_rsp.gnt     ),
    .slave_rvalid_o     ( dbg_mem_obi_rsp.rvalid  ),
    .slave_rdata_o      ( dbg_mem_obi_rsp.r.rdata ),
    .slave_rid_o        ( dbg_mem_obi_rsp.r.rid   ),

    .master_req_o       ( dbg_req_obi_req.req     ),
    .master_addr_o      ( dbg_req_obi_req.a.addr  ),
    .master_we_o        ( dbg_req_obi_req.a.we    ),
    .master_wdata_o     ( dbg_req_obi_req.a.wdata ),
    .master_be_o        ( dbg_req_obi_req.a.be    ),
    .master_gnt_i       ( dbg_req_obi_rsp.gnt     ),
    .master_rvalid_i    ( dbg_req_obi_rsp.rvalid  ),
    .master_rdata_i     ( dbg_req_obi_rsp.r.rdata ),
    .master_err_i       ( dbg_req_obi_rsp.r.err   ),
    .master_other_err_i ( 1'b0                    ),

    .dmi_rst_ni         ( dmi_rst_n      ),
    .dmi_req_valid_i    ( dmi_req_valid  ),
    .dmi_req_ready_o    ( dmi_req_ready  ),
    .dmi_req_i          ( dmi_req        ),

    .dmi_resp_valid_o   ( dmi_resp_valid ),
    .dmi_resp_ready_i   ( dmi_resp_ready ),
    .dmi_resp_o         ( dmi_resp       )
  );
  // unused
  assign dbg_mem_obi_rsp.r.r_optional = 1'b0;
  assign dbg_mem_obi_rsp.r.err        = 1'b0;

  // -----------------
  // Main Interconnect
  // -----------------

  obi_xbar #(
    .SbrPortObiCfg      ( MgrObiCfg            ),
    .MgrPortObiCfg      ( SbrObiCfg            ),
    .sbr_port_obi_req_t ( mgr_obi_req_t        ),
    .sbr_port_a_chan_t  ( mgr_obi_a_chan_t     ),
    .sbr_port_obi_rsp_t ( mgr_obi_rsp_t        ),
    .sbr_port_r_chan_t  ( mgr_obi_r_chan_t     ),
    .mgr_port_obi_req_t ( sbr_obi_req_t        ),
    .mgr_port_obi_rsp_t ( sbr_obi_rsp_t        ),
    .NumSbrPorts        ( NumXbarManagers      ),
    .NumMgrPorts        ( NumXbarSubordinates  ),
    .NumMaxTrans        ( 2                    ),
    .NumAddrRules       ( $size(CrocAddrMap)   ),
    .addr_map_rule_t    ( addr_map_rule_t      ),
    .UseIdForRouting    ( 1'b0                 ),
    .Connectivity       ( XbarConnectivity     )
  ) i_main_xbar (
    .clk_i,
    .rst_ni ( sys_rst_n ),
    .testmode_i,

    // connections between managers and crossbar
    .sbr_ports_req_i  ( xbar_mgr_obi_req ),
    .sbr_ports_rsp_o  ( xbar_mgr_obi_rsp ),
    // connections between crossbar and subordinates
    .mgr_ports_req_o  ( all_sbr_obi_req ),
    .mgr_ports_rsp_i  ( all_sbr_obi_rsp ),

    .addr_map_i       ( CrocAddrMap ),
    .en_default_idx_i ( '1 ),
    .default_idx_i    ( '0 )
  );

  // -----------------
  // Memories
  // -----------------
  localparam int unsigned SramBankAddrWidth = cf_math_pkg::idx_width(SramBankNumWords);

  for (genvar i = 0; i < NumSramBanks; i++) begin : gen_sram_bank
    logic bank_req, bank_we, bank_gnt, bank_single_err;
    logic [SbrObiCfg.AddrWidth-1:0] bank_byte_addr;
    logic [SramBankAddrWidth-1:0] bank_word_addr;
    logic [SbrObiCfg.DataWidth-1:0] bank_wdata, bank_rdata;
    logic [SbrObiCfg.DataWidth/8-1:0] bank_be;

    obi_sram_shim #(
      .ObiCfg    ( SbrObiCfg     ),
      .obi_req_t ( sbr_obi_req_t ),
      .obi_rsp_t ( sbr_obi_rsp_t )
    ) i_sram_shim (
      .clk_i,
      .rst_ni ( sys_rst_n ),

      .obi_req_i ( xbar_mem_bank_obi_req[i] ),
      .obi_rsp_o ( xbar_mem_bank_obi_rsp[i] ),

      .req_o   ( bank_req       ),
      .we_o    ( bank_we        ),
      .addr_o  ( bank_byte_addr ),
      .wdata_o ( bank_wdata     ),
      .be_o    ( bank_be        ),

      .gnt_i   ( bank_gnt   ),
      .rdata_i ( bank_rdata )
    );

    assign bank_word_addr = bank_byte_addr[SbrObiCfg.AddrWidth-1:2];

    tc_sram_impl #(
      .NumWords  ( SramBankNumWords ),
      .DataWidth ( 32 ),
      .NumPorts  (  1 ),
      .Latency   (  1 )
    ) i_sram (
      .clk_i,
      .rst_ni ( sys_rst_n ),

      .impl_i  ( sram_impl      ),
      .impl_o  (),

      .req_i   ( bank_req       ),
      .we_i    ( bank_we        ),
      .addr_i  ( bank_word_addr ),

      .wdata_i ( bank_wdata ),
      .be_i    ( bank_be    ),
      .rdata_o ( bank_rdata )
    );

    assign bank_gnt = 1'b1; // always ready for request
  end


  // Xbar space error subordinate
  obi_err_sbr #(
    .ObiCfg      ( SbrObiCfg     ),
    .obi_req_t   ( sbr_obi_req_t ),
    .obi_rsp_t   ( sbr_obi_rsp_t ),
    .NumMaxTrans ( 1             ),
    .RspData     ( 32'hBADCAB1E  )
  ) i_xbar_err (
    .clk_i,
    .rst_ni ( sys_rst_n ),
    .testmode_i,
    .obi_req_i  ( xbar_error_obi_req ),
    .obi_rsp_o  ( xbar_error_obi_rsp )
  );


  // -----------------
  // Peripherals
  // -----------------

  // demultiplex to peripherals according to address map
  logic [cf_math_pkg::idx_width(NumPeriphs)-1:0] periph_idx;

  addr_decode #(
    .NoIndices ( NumPeriphs                     ),
    .NoRules   ( $size(PeriphAddrMap)           ),
    .addr_t    ( logic[SbrObiCfg.DataWidth-1:0] ),
    .rule_t    ( addr_map_rule_t                ),
    .Napot     ( 1'b0                           )
  ) i_addr_decode_periphs (
    .addr_i           ( xbar_periph_obi_req.a.addr ),
    .addr_map_i       ( PeriphAddrMap              ),
    .idx_o            ( periph_idx                 ),
    .dec_valid_o      (),
    .dec_error_o      (),
    .en_default_idx_i ( 1'b1        ),
    .default_idx_i    ( PeriphError )
  );

  obi_demux #(
    .ObiCfg      ( SbrObiCfg     ),
    .obi_req_t   ( sbr_obi_req_t ),
    .obi_rsp_t   ( sbr_obi_rsp_t ),
    .NumMgrPorts ( NumPeriphs    ),
    .NumMaxTrans ( 2             )
  ) i_obi_demux (
    .clk_i,
    .rst_ni ( sys_rst_n ),

    .sbr_port_select_i ( periph_idx          ),
    .sbr_port_req_i    ( xbar_periph_obi_req ),
    .sbr_port_rsp_o    ( xbar_periph_obi_rsp ),

    .mgr_ports_req_o   ( all_periph_obi_req  ),
    .mgr_ports_rsp_i   ( all_periph_obi_rsp  )
  );

  // SoC Control
  soc_ctrl_regs #(
    .obi_req_t       ( sbr_obi_req_t ),
    .obi_rsp_t       ( sbr_obi_rsp_t ),
    .BootAddrDefault ( BootAddr      )
  ) i_soc_ctrl (
    .clk_i,
    .rst_ni ( sys_rst_n ),
    .obi_req_i  ( soc_ctrl_obi_req ),
    .obi_rsp_o  ( soc_ctrl_obi_rsp ),
    .fetch_en_o ( fetch_enable     ),
    .sram_dly_o ( sram_impl        )
  );

  // UART
  obi_uart #(
    .ObiCfg    ( SbrObiCfg     ),
    .obi_req_t ( sbr_obi_req_t ),
    .obi_rsp_t ( sbr_obi_rsp_t )
  ) i_uart (
    .clk_i,
    .rst_ni ( sys_rst_n ),

    .obi_req_i ( uart_obi_req ),
    .obi_rsp_o ( uart_obi_rsp ),
    .irq_o     ( uart_irq     ),
    .irq_no    (),

    .rxd_i     ( uart_rx_i ),
    .txd_o     ( uart_tx_o ),

    // Modem control pins are optional
    .cts_ni    ( 1'b1 ),
    .dsr_ni    ( 1'b1 ),
    .ri_ni     ( 1'b1 ),
    .cd_ni     ( 1'b1 ),
    .rts_no    (),
    .dtr_no    (),
    .out1_no   (),
    .out2_no   ()
);

  // GPIO
  gpio #(
    .ObiCfg    ( SbrObiCfg     ),
    .obi_req_t ( sbr_obi_req_t ),
    .obi_rsp_t ( sbr_obi_rsp_t ),
    .GpioCount ( GpioCount     )
  ) i_gpio (
    .clk_i,
    .rst_ni ( sys_rst_n ),
    .gpio_i,
    .gpio_o,
    .gpio_out_en_o,
    .gpio_in_sync_o,
    .interrupt_o    ( gpio_irq     ),
    .obi_req_i      ( gpio_obi_req ),
    .obi_rsp_o      ( gpio_obi_rsp )
  );

  // I2C host: OBI to APB, then apb_i2c (OpenCores I2C master). apb_i2c ignores the APB byte strobes, so software
  // writes its registers as full 32-bit words. scl_pad_o and sda_pad_o are always 0: the pads only pull low.
  `APB_TYPEDEF_ALL(i2c_apb, logic [SbrObiCfg.AddrWidth-1:0], logic [SbrObiCfg.DataWidth-1:0],
                   logic [SbrObiCfg.DataWidth/8-1:0])
  i2c_apb_req_t  i2c_apb_req;
  i2c_apb_resp_t i2c_apb_rsp, i2c_apb_rsp_core;
  logic          i2c_scl_oen, i2c_sda_oen;

  obi_to_apb #(
    .ObiCfg    ( SbrObiCfg      ),
    .obi_req_t ( sbr_obi_req_t  ),
    .obi_rsp_t ( sbr_obi_rsp_t  ),
    .apb_req_t ( i2c_apb_req_t  ),
    .apb_rsp_t ( i2c_apb_resp_t )
  ) i_i2c_obi_to_apb (
    .clk_i,
    .rst_ni    ( sys_rst_n   ),
    .obi_req_i ( i2c_obi_req ),
    .obi_rsp_o ( i2c_obi_rsp ),
    .apb_req_o ( i2c_apb_req ),
    .apb_rsp_i ( i2c_apb_rsp )
  );

  apb_i2c #(
    .APB_ADDR_WIDTH ( 12 )
  ) i_i2c (
    .HCLK         ( clk_i                    ),
    .HRESETn      ( sys_rst_n                ),
    .PADDR        ( i2c_apb_req.paddr[11:0]  ),
    .PWDATA       ( i2c_apb_req.pwdata       ),
    .PWRITE       ( i2c_apb_req.pwrite       ),
    .PSEL         ( i2c_apb_req.psel         ),
    .PENABLE      ( i2c_apb_req.penable      ),
    .PRDATA       ( i2c_apb_rsp_core.prdata  ),
    .PREADY       ( i2c_apb_rsp_core.pready  ),
    .PSLVERR      ( i2c_apb_rsp_core.pslverr ),
    .interrupt_o  ( i2c_irq                  ),
    .scl_pad_i    ( i2c_scl_i                ),
    .scl_pad_o    (                          ),
    .scl_padoen_o ( i2c_scl_oen              ),
    .sda_pad_i    ( i2c_sda_i                ),
    .sda_pad_o    (                          ),
    .sda_padoen_o ( i2c_sda_oen              )
  );
  // apb_i2c ties PREADY to 1. obi_to_apb starts the access phase only when PREADY is low in the setup phase
  // (tsxn_in_progress <= psel & ~pready, the same in pulp-platform/obi master), so with PREADY always 1 it never
  // raised PENABLE and the OBI response never came: the core hung on the first I2C access. APB gives PREADY a
  // meaning only in the access phase, so masking it with PENABLE is legal: every access takes 2 APB cycles.
  assign i2c_apb_rsp = '{
    pready:  i2c_apb_rsp_core.pready & i2c_apb_req.penable,
    prdata:  i2c_apb_rsp_core.prdata,
    pslverr: i2c_apb_rsp_core.pslverr
  };
  assign i2c_scl_oe_o = ~i2c_scl_oen;
  assign i2c_sda_oe_o = ~i2c_sda_oen;

  // CLINT
  clint #(
    .obi_req_t ( sbr_obi_req_t ),
    .obi_rsp_t ( sbr_obi_rsp_t )
  ) i_clint (
    .clk_i,
    .rst_ni ( sys_rst_n ),
    .rtc_i          ( ref_clk_i          ),
    .software_irq_o ( clint_software_irq ),
    .timer_irq_o    ( clint_timer_irq    ),
    .obi_req_i      ( clint_obi_req      ),
    .obi_rsp_o      ( clint_obi_rsp      )
  );

  // OBI timer
  obi_timer #(
    .obi_req_t ( sbr_obi_req_t ),
    .obi_rsp_t ( sbr_obi_rsp_t )
  ) i_obi_timer (
    .clk_i,
    .rst_ni ( sys_rst_n ),
    .obi_req_i  ( timer_obi_req ),
    .obi_rsp_o  ( timer_obi_rsp ),
    .expired_o  ( obi_timer_irq ),
    .overflow_o ()
  );

  // Pin control: pin mux of the dedicated pins and PWM (rtl/obi_pinctrl)
  // PINMUX bit 4 (spi_sck) cannot be set: SCK is a forwarded clock and gets no mux (croc_soc.sv)
  obi_pinctrl #(
    .obi_req_t  ( sbr_obi_req_t ),
    .obi_rsp_t  ( sbr_obi_rsp_t ),
    .PinmuxMask ( 12'hFEF       )
  ) i_obi_pinctrl (
    .clk_i,
    .rst_ni    ( sys_rst_n       ),
    .obi_req_i ( pinctrl_obi_req ),
    .obi_rsp_o ( pinctrl_obi_rsp ),
    .pinmux_o,
    .pwm_o,
    .pwm_en_o
  );

  // Watchdog (rtl/obi_wdt): on the external reset only, so its status survives the reset it makes
  obi_wdt #(
    .obi_req_t ( sbr_obi_req_t ),
    .obi_rsp_t ( sbr_obi_rsp_t )
  ) i_obi_wdt (
    .clk_i,
    .rst_ni,
    .debug_halted_i ( debug_halted ),
    .obi_req_i      ( wdt_obi_req  ),
    .obi_rsp_o      ( wdt_obi_rsp  ),
    .rst_o          ( wdt_rst      )
  );

  // Bootrom
  bootrom #(
    .ObiCfg    ( SbrObiCfg     ),
    .obi_req_t ( sbr_obi_req_t ),
    .obi_rsp_t ( sbr_obi_rsp_t )
  ) i_bootrom (
    .clk_i,
    .rst_ni ( sys_rst_n ),
    .obi_req_i ( bootrom_obi_req ),
    .obi_rsp_o ( bootrom_obi_rsp )
  );

  // Peripheral space error subordinate
  obi_err_sbr #(
    .ObiCfg      ( SbrObiCfg     ),
    .obi_req_t   ( sbr_obi_req_t ),
    .obi_rsp_t   ( sbr_obi_rsp_t ),
    .NumMaxTrans ( 1             ),
    .RspData     ( 32'hBADCAB1E  )
  ) i_periph_err (
    .clk_i,
    .rst_ni ( sys_rst_n ),
    .testmode_i,
    .obi_req_i   ( error_obi_req ),
    .obi_rsp_o   ( error_obi_rsp )
  );

endmodule
