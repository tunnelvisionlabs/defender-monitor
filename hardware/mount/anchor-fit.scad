// OpenSCAD 2021.01, mm. Small registration coupon; no camera load.
use <screw-anchor.scad>
print_orientation = true;
$fn = 96;

// Front arms lie flat on the bed; rearward guides rise upward. The thin fork
// starts 3 mm above the bed and needs build-plate supports under that small area.
// Remove support cleanly without thinning or bending the accepted 1 mm tab.
if (print_orientation)
  translate([0, 0, 4]) rotate([180, 0, 0]) installed_anchor();
else installed_anchor();
