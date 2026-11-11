// OpenSCAD 2021.01, mm. V01 frame fit passed; V02 bevel fit remains pending.
// Installed front view: +X right, +Y up, +Z out, outer flange corner at origin.
include <mount-layout.scad>
use <screw-anchor.scad>
use <display-tray.scad>

print_orientation = true;
show_reference = false;
geometry_id = "carrier-prototype-02";
$fn = 96;
epsilon = 0.01;

// Share the revised conical interface and preserve the measured optical pose.
seat_rear_z = tray_contact_z - tray_contact_height();
seat_front_z = seat_rear_z + seat_total_height();

// Trial frame sizes and support locations, not measured panel keepouts.
// Two 8 mm rests are above the indicator rectangle and brace the cantilever.
rest_diameter = 8;
rest_y = -45;
rest_x_offsets = [-27.4, 27.4];
beam_diameter = 8;
beam_end = [screen_xy.x + 20, screen_xy.y + 18, seat_rear_z];
anchor_root = [screw_xy.x, -1, 2];
riser_top_z = 26;
assert(rest_y - rest_diameter / 2 > -indicator_top);
assert(seat_rear_z > lens_z);
assert(riser_top_z > panel_face_above_screw_seat);
echo(geometry_id = geometry_id, lens_to_panel_target = lens_to_panel,
     tray_contact_z = tray_contact_z, panel_rest_z = panel_face_above_screw_seat);

module frame_link(a, b) {
  hull() {
    translate(a) cylinder(d = beam_diameter, h = 4);
    translate(b) cylinder(d = beam_diameter, h = 4);
  }
}

module installed_carrier() {
  difference() {
    union() {
      installed_anchor();
      translate([screen_xy.x, screen_xy.y, seat_rear_z]) seat();
      // Rise on the flat corner before crossing the uncertain raised bevel.
      // The anchor's accepted fork, face contacts, and guides stay unchanged.
      translate(anchor_root)
        cylinder(d = beam_diameter, h = riser_top_z + 4 - anchor_root.z);
      frame_link([anchor_root.x, anchor_root.y, riser_top_z], beam_end);
      for (dx = rest_x_offsets)
        translate([screen_xy.x + dx, rest_y, panel_face_above_screw_seat])
          cylinder(d = rest_diameter,
                   h = seat_rear_z + 1 - panel_face_above_screw_seat);
    }
    // Keep frame material out of the accepted recess and through-opening.
    // The tray must seat on the matching bevel and rotate by hand.
    translate([screen_xy.x, screen_xy.y, seat_rear_z])
      seat_cutout(back_extension = seat_rear_z + 21);
  }
}

module reference_geometry() {
  // Reference markers only; no housing outline, FOV, or lens diameter assumed.
  color([0.1, 0.35, 0.85, 0.4])
    translate([-indicator_right - indicator_width,
               -indicator_top - indicator_height, panel_face_above_screw_seat])
      cube([indicator_width, indicator_height, 0.3]);
  color([0.05, 0.65, 0.25, 0.3])
    translate([screen_xy.x, screen_xy.y, screen_z - 0.3])
      cylinder(d = stack_width, h = 0.3);
  color([0.95, 0.35, 0.05])
    translate([aim_xy.x, aim_xy.y, panel_face_above_screw_seat])
      cylinder(d = 0.6, h = lens_to_panel);
}

// Recess lip on the bed; flange guides rise upward. Build-plate supports are
// needed for projecting rib/leg joins and the raised fork. The 45-degree seat
// has no square unsupported shoulder. Print its new matching tray separately.
if (print_orientation)
  translate([0, 0, seat_front_z]) rotate([180, 0, 0]) installed_carrier();
else {
  installed_carrier();
  if (show_reference) reference_geometry();
}
