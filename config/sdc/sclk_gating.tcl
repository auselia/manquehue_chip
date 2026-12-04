# No clock gating check on the SCLK mux of the ADC reader, and no adc_sclk path into the GPIO synchronizers
# Author: Nicolás Villegas - Universidad de los Andes, Chile
# usage: source in mode_func.tcl, 04_cts.tcl and signoff/sta/sta_corner.tcl
# in:  the open design
# out: the constraint
# The SCLK mux selects the gated clock (gclk) or SCLK_HALF with fhalf_q. fhalf_q changes only at the start of a
# frame, while gate_en_q is 0 and gclk is still, so the switch cannot glitch. The tools put a clock gating check on
# the gates of that mux as if gclk ran: it is not a real check, and hold fixing on it only adds delay cells.
# The mux is in gates only after compile, so 04_cts.tcl calls this again before clock_opt. Before compile it finds
# no leaf cell and does nothing.
proc sclk_mux_no_gating_check {} {
  set nets [get_nets -quiet -hierarchical *adc_rdr*gclk]
  if {[sizeof_collection $nets] == 0} { return }
  # every combinational cell after gclk: the inverter, the mux gates, the bus mux and the buffers to the pad. The
  # inverter can come before the gates that the check is on.
  set cells [filter_collection [all_fanout -from $nets -only_cells -flat] "is_combinational == true"]
  # and every combinational cell on the way to the SCK pad: synthesis can build the bus mux (rf_own_q, radio or ADC)
  # with gates that are not after gclk. Its select also changes only while both clocks are idle (rf_spi waits for the
  # bus grant with CS high and SCLK at CPOL).
  set sck [get_ports -quiet spi_sck_o]
  if {[sizeof_collection $sck] > 0} {
    set cells [add_to_collection -unique $cells \
        [filter_collection [all_fanin -to $sck -only_cells -flat -trace_arcs all] "is_combinational == true"]]
  }
  if {[sizeof_collection $cells] == 0} { return }
  set_disable_clock_gating_check $cells
  puts "INFO: no clock gating check on [sizeof_collection $cells] cell(s) of the ADC SCLK mux"
}
sclk_mux_no_gating_check

# With the pin mux, the GPIO synchronizers read the SPI pads, among them the shared MISO (spi_sd_i), which has an
# input delay against adc_sclk. A 2-FF synchronizer has no timing path to meet: no path from adc_sclk to it.
set GPIO_SYNC_FLOPS [get_cells -quiet -hierarchical -filter "is_sequential == true && full_name =~ *i_gpio*i_sync*"]
if {[sizeof_collection $GPIO_SYNC_FLOPS] > 0} {
  set_false_path -from [get_clocks adc_sclk] -to $GPIO_SYNC_FLOPS
}
