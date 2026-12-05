# Step 4: clock tree synthesis and clock optimization
# Author: Viktor Schneider (IMS, Leibniz University Hannover). Adapted by Nicolás Villegas - Universidad de los Andes
# usage: make cts      (fc_shell in work/)
# in:  block synthesis
# out: block cts
source [file dirname [info script]]/lib/open_lib.tcl
open_block synthesis

source $CONFIG_DIR/sdc/design_rules.tcl
design_rules

# The clock uncertainty after CTS, and a larger hold margin while implementing (config/clocks.tcl).
# lib/export_signoff.tcl writes the sign-off hold values.
foreach s [get_attribute [get_scenarios] -name name] {
  current_scenario $s
  set_clock_uncertainty -setup $SETUP_UNCERT_CTS [get_clocks clock]
  set_clock_uncertainty -hold $HOLD_UNCERT_IMPL [get_clocks clock]
  set_clock_uncertainty -hold $JTAG_HOLD_UNCERT_IMPL [get_clocks jtag_tck]
}

# The SRAM clock pins get a larger hold margin while implementing. lib/export_signoff.tcl removes it.
set SRAM_CLK_PINS [get_pins -quiet -of_objects [get_cells -quiet -hierarchical -filter "ref_name =~ gf180mcu_fd_ip_sram__*"] -filter "is_clock_pin == true"]
if {[sizeof_collection $SRAM_CLK_PINS] > 0} {
  foreach s [get_attribute [get_scenarios] -name name] {
    current_scenario $s
    set_clock_uncertainty -hold $SRAM_HOLD_UNCERT_IMPL $SRAM_CLK_PINS
  }
}

# The ADC SCLK mux is in gates now: no clock gating check on it
source $CONFIG_DIR/sdc/sclk_gating.tcl

# The cells kept out of synthesis may fix hold now. CTS uses only the clock cells of CTS_CELLS.
set_lib_cell_purpose -include {hold optimization} [get_lib_cells $SYN_IGNORE_CELLS]
set_lib_cell_purpose -exclude cts [get_lib_cells]
set_lib_cell_purpose -include cts [get_lib_cells $CTS_CELLS]

set_app_options -name clock_opt.flow.enable_clock_power_recovery      -value false
set_app_options -name cts.optimize.enable_area_recovery_in_local_skew -value false

# The clk_i port is the output of an input pad (pad_clk_i/Y, 0.5 pF limit in the chip). With an ideal port, CTS hung
# 36 clock gates and 3 inverters directly on it (Dec 2026 tile: 0.84 pF on the pad, fanout 40 in the chip STA). A weak
# driver and a load limit make CTS buffer the root.
foreach s [get_attribute [get_scenarios] -name name] {
  current_scenario $s
  set_driving_cell -lib_cell gf180mcu_fd_sc_mcu7t5v0__clkbuf_2 -pin Z [get_ports clk_i]
  set_max_capacitance 0.2 [get_ports clk_i]
  set_max_fanout 4 [get_ports clk_i]
}

clock_opt

set CLK_LOADS [get_pins -quiet -leaf -of_objects [get_nets -of_objects [get_ports clk_i]] -filter "direction == in"]
puts "INFO: clk_i port drives [sizeof_collection $CLK_LOADS] pin(s): [lsort -unique [get_attribute [get_cells -of_objects $CLK_LOADS] ref_name]]"

set ACTIVE_STEP "04_cts"
source [file dirname [info script]]/lib/reporting.tcl

save_block -as cts