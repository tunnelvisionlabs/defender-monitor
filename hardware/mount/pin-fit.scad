// OpenSCAD 2021.01; units mm. Five separate, labeled pin-fit keys in one STL.
// Print flat: pins rise in +Z, as they will on the tray. Face away from the
// board center with the handle when testing one boss at a time.
include <measurements.scad>
use <locating-pin.scad>

// Chosen trials, not measured hole diameters or final tray dimensions.
pin_diameters = [1.2, 1.4, 1.6, 1.8, 2.0];
pin_height = 2.0; // Includes lead-in; leaves 0.5 mm of reported depth unused.
base_height = 1.2;
label_depth = 0.4;
spacing = 11;
$fn = 64;

assert(pin_height < display_boss_usable_depth,
       "Gauge must not use the full reported boss depth");
assert(base_height > label_depth && label_depth > 0);

module key(diameter) {
  assert(diameter > 0.3 && diameter < 4);
  union() {
    difference() {
      // Small contact end near the boss, wider handle kept outside the board.
      linear_extrude(height = base_height)
        hull() {
          circle(d = 4);
          translate([0, 9]) circle(d = 8);
        }
      // Identification only; font does not affect functional pin geometry.
      translate([0, 9, base_height - label_depth])
        linear_extrude(height = label_depth + 0.01)
          text(str(diameter), size = 3.5, font = "Liberation Sans:style=Bold",
               halign = "center", valign = "center");
    }
    translate([0, 0, base_height]) locating_pin(diameter, pin_height);
  }
}

for (i = [0:len(pin_diameters) - 1])
  translate([(i - (len(pin_diameters) - 1) / 2) * spacing, 0, 0])
    key(pin_diameters[i]);
