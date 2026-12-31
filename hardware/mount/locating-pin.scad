// Units mm. Origin is the support's mating face, +Z points into the boss.
// Extends 0.01 mm below that face for a reliable Boolean union with support;
// the tip is exactly height above it. Matches the physically tried pin gauge.
// Invalid dimensions stop rendering. No placement or other side effects.
module locating_pin(diameter, height) {
  lead_height = 0.2;
  lead_diameter_reduction = 0.3;
  join_overlap = 0.01;
  assert(height > lead_height && diameter > lead_diameter_reduction);
  // Keep the gauge's functional tessellation independent of the host model.
  translate([0, 0, -join_overlap])
    cylinder(d = diameter, h = height - lead_height + 2 * join_overlap, $fn = 64);
  translate([0, 0, height - lead_height])
    cylinder(d1 = diameter, d2 = diameter - lead_diameter_reduction,
             h = lead_height, $fn = 64);
}
