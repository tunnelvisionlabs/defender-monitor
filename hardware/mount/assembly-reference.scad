// OpenSCAD 2021.01 reference drawing ONLY: not a printable carrier.
// Units: mm. Installed front view: +X right, +Y up, +Z toward the viewer.
// Origin: intersection of outer top/right flange datums at screw-seat depth.
// This displays reported envelopes and datum guides, not enclosure surfaces,
// PCB shape, actual lens diameter, button width, or retaining features.
include <mount-layout.scad>
$fn = 96;
echo(screw_center_xyz = [screw_xy[0], screw_xy[1], 0],
     lens_center_xyz = [aim_xy[0], aim_xy[1], lens_z],
     screen_front_center_xyz = [screen_xy[0], screen_xy[1], screen_z],
     tray_contact_z = tray_contact_z);

// Drawing line widths/marker sizes below are annotations, not product sizes.
module segment(a, b, diameter = 0.45) {
  hull() {
    translate(a) sphere(d = diameter, $fn = 12);
    translate(b) sphere(d = diameter, $fn = 12);
  }
}

module ring_at(xy, z, diameter, line_width = 0.45) {
  translate([xy[0], xy[1], z])
    linear_extrude(height = 0.2)
      difference() {
        circle(d = diameter);
        circle(d = diameter - 2 * line_width);
      }
}

// Gray L: only the outer flange coordinate datums, not a housing outline.
color([0.35, 0.38, 0.42]) {
  segment([-115, 0, 0], [0, 0, 0], 0.65);
  segment([0, 0, 0], [0, -105, 0], 0.65);
  ring_at(screw_xy, 0, head_diameter);
  ring_at(screw_xy, 0, shaft_diameter, 0.3);
}

// Blue rectangle: measured optical target on the flat indicator-face plane.
color([0.1, 0.35, 0.85]) {
  xy = [[-indicator_right, -indicator_top],
        [-indicator_right - indicator_width, -indicator_top],
        [-indicator_right - indicator_width, -indicator_top - indicator_height],
        [-indicator_right, -indicator_top - indicator_height]];
  for (i = [0:3])
    segment([xy[i][0], xy[i][1], panel_face_above_screw_seat],
            [xy[(i + 1) % 4][0], xy[(i + 1) % 4][1], panel_face_above_screw_seat]);
}

// Green wire envelope: gross 43 mm round-screen projection and 28.7 mm depth.
// It does not define a mounting diameter or a solid volume of electronics.
color([0.05, 0.55, 0.25]) {
  ring_at(screen_xy, lens_z, stack_width);
  ring_at(screen_xy, screen_z, stack_width, 0.8);
  for (angle = [0:90:270]) {
    x = screen_xy[0] + stack_width / 2 * cos(angle);
    y = screen_xy[1] + stack_height / 2 * sin(angle);
    segment([x, y, lens_z], [x, y, screen_z], 0.35);
  }
}

// Orange: lens-axis marker and provisional panel clearance; no FOV is assumed.
color([0.95, 0.35, 0.05]) {
  translate([aim_xy[0], aim_xy[1], lens_z]) sphere(d = 2.0);
  segment([aim_xy[0], aim_xy[1], panel_face_above_screw_seat],
          [aim_xy[0], aim_xy[1], lens_z], 0.65);
  ring_at(aim_xy, panel_face_above_screw_seat, 3, 0.4);
}

// Purple ring marks the measured tray/boss contact depth only. It is not a
// registered tray outline: its PCB-pattern rotation is still unmeasured.
color([0.55, 0.15, 0.65]) ring_at(screen_xy, tray_contact_z, 50, 0.45);

// Dashed brown guide: POWER top's measured Y only. Width is unmeasured.
power_y = -indicator_top - indicator_height - power_gap_below_indicators;
color([0.6, 0.25, 0.15])
  for (x = [-102:6:-48])
    segment([x, power_y, panel_face_above_screw_seat],
            [x + 3, power_y, panel_face_above_screw_seat], 0.5);
