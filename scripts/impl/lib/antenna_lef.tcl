# Abstract (LEF) of croc_soc again, from the saved finish block, with the hierarchical antenna properties
# Author: Nicolás Villegas - Universidad de los Andes, Chile
# usage: source at the end of 06_finish.tcl, after save_block -as finish
# in:  block finish, PG_PIN_BAND, LEF_OUT, lib/lef_wrap.tcl
# out: LEF_OUT with ANTENNAGATEAREA, ANTENNADIFFAREA, ANTENNAPARTIAL* and ANTENNAMAXAREACAR on the pins
# The parent flow (LibreLane) checks antennas on the nets to the croc_soc pins. Without these properties it sees no
# gate and no wire inside croc_soc. derive_hier_antenna_property needs the DESIGN and the FRAME view of the block.
# If a command fails, the LEF that 06_finish.tcl wrote before (no antenna properties) stays.
proc antenna_lef {} {
  global PG_PIN_BAND LEF_OUT
  open_block finish
  create_frame -block_core_margin [list [list Metal4 $PG_PIN_BAND] [list Metal5 $PG_PIN_BAND]]
  save_block
  derive_hier_antenna_property -design_name [get_attribute [current_block] name]
  save_block
  set tmp ${LEF_OUT}.ant
  write_lef -design [current_block] -include cell $tmp
  set fh [open $tmp r]; set lef_text [read $fh]; close $fh
  # the same edits as in 06_finish.tcl: no OVERLAP layer, POLYGON lines of at most 8 points
  regsub -all {LAYER OVERLAP\n  TYPE OVERLAP ;\nEND OVERLAP\n\n?} $lef_text "" lef_text
  regsub -all {    LAYER OVERLAP ;\n(?:      [^\n]*\n)+} $lef_text "" lef_text
  set lef_text [lef_wrap_polygons $lef_text]
  set n [regexp -all {ANTENNAGATEAREA} $lef_text]
  if {$n == 0} { error "no ANTENNAGATEAREA in the new LEF" }
  set fh [open $LEF_OUT w]; puts -nonewline $fh $lef_text; close $fh
  file delete $tmp
  puts "INFO: Wrote LEF      -> $LEF_OUT (hierarchical antenna properties, $n ANTENNAGATEAREA)"
}
if {[catch antenna_lef msg]} { puts "Warning: antenna_lef: $msg. The LEF has no antenna properties." }
