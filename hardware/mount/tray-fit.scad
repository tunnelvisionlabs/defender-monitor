// OpenSCAD 2021.01, mm. Separate tray and recess fit pieces.
use <display-tray.scad>
// 0: two loose parts laid out for printing; 1: tray; 2: recess/seat ring.
part = 0;
$fn = 96;
assert(part == 0 || part == 1 || part == 2);

// Match the carrier's front-face-down orientation to test its actual overhang.
module print_seat() {
  translate([0, 0, seat_total_height()]) rotate([180, 0, 0]) seat();
}

if (part == 1) tray();
else if (part == 2) print_seat();
else {
  translate([-32, 0, 0]) tray();
  translate([32, 0, 0]) print_seat();
}
