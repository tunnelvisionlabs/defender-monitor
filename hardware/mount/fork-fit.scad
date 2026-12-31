// OpenSCAD 2021.01; all dimensions are millimeters. No external libraries.
// Fit coupon only: test the captive screw interface before adding locating
// contacts, retention, or a camera load. Measured inputs are owner-reported.
include <measurements.scad>
use <fork-outline.scad>
tab_thickness = 1.0;

// Total added slot width, not clearance per side. Trial values: 0.2, 0.4, 0.6.
slot_clearance = 0.4;

// Prototype choices, not measured housing geometry. The fork extends beyond
// the head but stays clear of the reported lips. The handle stays inside both
// reported outer edge gaps; beveled lip shape and height are not modeled.
body_diameter = 11.0;
grip_width = 6.0;
grip_extension = 4.0;
grip_corner_radius = 0.75;

slot_width = shaft_diameter + slot_clearance;
head_radius = head_diameter / 2;
grip_end = head_radius + grip_extension;
$fn = 96;

assert(tab_thickness > 0 && tab_thickness <= 1.0,
       "Coupon exceeds the owner-confirmed tab thickness");
assert(slot_clearance > 0 && slot_width < head_diameter,
       "Slot must clear the shaft and retain nominal head overlap");
assert(grip_extension < min(head_top_gap, head_right_gap),
       "Grip extends beyond a measured outer housing edge");
assert(body_diameter >= head_diameter && body_diameter / 2 <
       head_radius + min(head_top_gap, head_right_gap,
                         head_left_lip_gap, head_bottom_lip_gap),
       "Fork extends beyond the reported clear region");
assert(grip_width > 2 * grip_corner_radius && grip_width <= head_diameter);

// Origin: shaft axis at the panel seating plane. +Z faces the viewer, +Y
// points toward the handle. The mouth opens toward -Y. In the installed view,
// this permits insertion down from above; rotate -90 degrees about Z for
// insertion left from the right. Housing rounding/raised rim are not modeled.
linear_extrude(height = tab_thickness)
  fork_outline(slot_width, head_diameter, body_diameter, grip_width,
               grip_extension, grip_corner_radius);
