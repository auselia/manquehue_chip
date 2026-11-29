# Line wrap of the POLYGON statements of a LEF, for Magic (06_finish.tcl, after write_lef)
# Author: Nicolás Villegas - Universidad de los Andes, Chile
# usage: source, then set text [lef_wrap_polygons $text]
# in:  the text of a LEF file
# out: the same text, every POLYGON with at most 8 points per line

# lef_wrap_polygons <text>: every POLYGON statement of a LEF text with at most 8 points per line. LEF allows a
# statement over several lines. Magic's LEF reader loses points of a long line ("Missing Y value in polygon point").
proc lef_wrap_polygons {text} {
  set out [list]
  foreach line [split $text "\n"] {
    if {![regexp {^(\s*)POLYGON\s+(.*?)\s*;\s*$} $line -> indent nums] || [llength $nums] <= 16} {
      lappend out $line
      continue
    }
    set chunks [list]
    for {set i 0} {$i < [llength $nums]} {incr i 16} {
      lappend chunks [join [lrange $nums $i [expr {$i + 15}]] " "]
    }
    lappend out "${indent}POLYGON [lindex $chunks 0]"
    foreach c [lrange $chunks 1 end] { lappend out "${indent}  $c" }
    set out [lreplace $out end end "[lindex $out end] ;"]
  }
  return [join $out "\n"]
}
