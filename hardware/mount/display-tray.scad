// OpenSCAD 2021.01, mm. Local +Z points toward the display screen.
// Shared tray/recess geometry. V02 replaces the square seat with mating
// 45-degree bevels; that revised interface still requires a printed fit check.
include <measurements.scad>
use <locating-pin.scad>

// Pin/boss and stack clearances passed on V01. Preserve their locations and
// the nominal seated front face while changing only the circular interface.
tray_diameter = 50;
tray_opening = 44;
tray_thickness = 2.4;
land_diameter = 3;
arm_anchor_radius = 23;
pin_height = 2.0;
pocket_diameter_clearance = 0.4;
tray_bevel_height = 1.7;
tray_rear_offset = 1.6;
front_lip_clearance = 0.2;
throat_diameter = 47;
seat_diameter = 56;
epsilon = 0.01;
$fn = 96;

pocket_diameter = tray_diameter + pocket_diameter_clearance;
seat_height = tray_rear_offset + tray_thickness + front_lip_clearance;
tray_rear_radius = tray_diameter / 2 - tray_bevel_height;
// Align the cone intercepts at the intended seated depth. Applying radial
// clearance to the mating bevel itself would also shift its axial seating.
seat_bevel_start = tray_rear_offset + throat_diameter / 2 - tray_rear_radius;
seat_bevel_height = (pocket_diameter - throat_diameter) / 2;
seat_bevel_end = seat_bevel_start + seat_bevel_height;
assert(tray_opening > max(stack_width, stack_height));
assert(tray_opening < throat_diameter && throat_diameter < tray_diameter);
assert(pocket_diameter > tray_diameter && seat_diameter > pocket_diameter);
assert(tray_bevel_height > 0 && tray_bevel_height < tray_thickness);
assert(tray_rear_radius > tray_opening / 2);
assert(seat_bevel_start > 0 && seat_bevel_end < seat_height);
assert(pin_height < display_boss_usable_depth);

module tray_outline() {
  union() {
    difference() {
      circle(d = tray_diameter);
      circle(d = tray_opening);
    }
    // Only the three boss locations intrude into the open center. This local
    // fit passed on the owner's stock assembly; preserve these support lands.
    for (p = display_mount_centers) {
      r = norm(p);
      anchor = p * (arm_anchor_radius / r);
      hull() {
        translate(p) circle(d = land_diameter);
        translate(anchor) circle(d = land_diameter);
      }
    }
  }
}

module tray() {
  union() {
    difference() {
      intersection() {
        linear_extrude(height = tray_thickness) tray_outline();
        union() {
          cylinder(r1 = tray_rear_radius, r2 = tray_diameter / 2,
                   h = tray_bevel_height);
          translate([0, 0, tray_bevel_height])
            cylinder(d = tray_diameter, h = tray_thickness - tray_bevel_height);
        }
      }
      // Reference mark only; it does not key or lock rotation.
      translate([-0.3, 22.3, tray_thickness - 0.4]) cube([0.6, 2.4, 0.4 + epsilon]);
    }
    for (p = display_mount_centers)
      translate([p[0], p[1], tray_thickness])
        locating_pin(display_trial_pin_diameter, pin_height);
  }
}

// Shared with the carrier so joining ribs cannot reintroduce a square ledge.
// Dimensions are local millimeters; extensions clear surrounding frame only.
function seat_total_height() = seat_height;
function tray_contact_height() = tray_rear_offset + tray_thickness;

module seat_cutout(back_extension = 0, front_extension = 0) {
  assert(back_extension >= 0 && front_extension >= 0);
  translate([0, 0, -epsilon - back_extension])
    cylinder(d = throat_diameter,
             h = seat_height + 2 * epsilon + back_extension + front_extension);
  translate([0, 0, seat_bevel_start])
    cylinder(d1 = throat_diameter, d2 = pocket_diameter, h = seat_bevel_height);
  translate([0, 0, seat_bevel_end])
    cylinder(d = pocket_diameter,
             h = seat_height - seat_bevel_end + epsilon + front_extension);
}

module seat() {
  difference() {
    cylinder(d = seat_diameter, h = seat_height);
    seat_cutout();
    translate([-0.3, 25.5, seat_height - 0.4]) cube([0.6, 2.2, 0.4 + epsilon]);
  }
}
