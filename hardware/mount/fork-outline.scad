// Shared 2D profile of the physically accepted captive-screw fork, in mm.
// Origin: shaft axis; +Y points toward the grip, mouth opens toward -Y.
// The caller supplies tessellation and extrudes the profile to its tab depth.
module fork_outline(slot_width, head_diameter, body_diameter = 11.0,
                    grip_width = 6.0, grip_extension = 4.0,
                    grip_corner_radius = 0.75) {
  grip_end = head_diameter / 2 + grip_extension;
  epsilon = 0.01;
  difference() {
    union() {
      circle(d = body_diameter);
      hull() {
        for (x = [-grip_width / 2 + grip_corner_radius,
                   grip_width / 2 - grip_corner_radius]) {
          translate([x, grip_corner_radius])
            circle(r = grip_corner_radius);
          translate([x, grip_end - grip_corner_radius])
            circle(r = grip_corner_radius);
        }
      }
    }
    circle(d = slot_width);
    translate([-slot_width / 2, -body_diameter / 2 - epsilon])
      square([slot_width, body_diameter / 2 + epsilon]);
  }
}
