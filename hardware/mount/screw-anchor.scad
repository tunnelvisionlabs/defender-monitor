// OpenSCAD 2021.01, mm. Shared anchor accepted in the printed local fit trial.
// Installed view: outer flange corner is [0,0,0], +X right, +Y up, +Z out.
// The flange lies at X/Y <= 0 and extends behind the screw-seat plane.
include <measurements.scad>
use <fork-outline.scad>

// Design choices for this physical trial, not measured fit tolerances.
tab_thickness = 1.0;
slot_width = 4.5;
arm_thickness = 4.0;
arm_width = 3.2;
guide_thickness = 2.4;
guide_length = 6.0;
guide_depth = 20.0;
edge_clearance = 0.1;
head_clearance_diameter = 9.3;
$fn = 96;

screw = [-head_diameter / 2 - head_right_gap,
         -head_diameter / 2 - head_top_gap];
outside = edge_clearance + guide_thickness / 2;
top_exit = [screw.x, outside];
right_exit = [outside, screw.y];
top_guide = [-flange_outer_guide_offset, outside];
right_guide = [outside, -flange_outer_guide_offset];

assert(tab_thickness <= 1 && arm_thickness > tab_thickness);
assert(slot_width > shaft_diameter && slot_width < head_diameter);
assert(guide_depth > 0 && guide_depth < flange_depth);
assert(edge_clearance > 0);
assert(head_clearance_diameter > head_diameter);
// The two guides can shift diagonally into edge contact within nominal slot
// clearance. Printed fit and the real flange edge profile still govern seating.
assert(sqrt(2) * edge_clearance < (slot_width - shaft_diameter) / 2);

module link(a, b, width) {
  hull() {
    translate(a) circle(d = width);
    translate(b) circle(d = width);
  }
}

module raised_arms() {
  difference() {
    union() {
      // Cross the face only within its flat corner border. Longer rails run
      // outside the edges so they do not rest on the bevel at 25 mm.
      link(screw + [0, 6.4], top_exit, arm_width);
      link(top_exit, top_guide, guide_thickness);
      link(screw + [6.4, 0], right_exit, arm_width);
      link(right_exit, right_guide, guide_thickness);
    }
    // Only the thin fork enters beneath the captive head.
    translate(screw) circle(d = head_clearance_diameter);
  }
}

module installed_anchor() {
  union() {
    translate([screw.x, screw.y, 0])
      linear_extrude(height = tab_thickness)
        fork_outline(slot_width, head_diameter);
    linear_extrude(height = arm_thickness) raised_arms();
    translate([top_guide.x - guide_length / 2, edge_clearance, -guide_depth])
      cube([guide_length, guide_thickness, guide_depth + arm_thickness]);
    translate([edge_clearance, right_guide.y - guide_length / 2, -guide_depth])
      cube([guide_thickness, guide_length, guide_depth + arm_thickness]);
  }
}
