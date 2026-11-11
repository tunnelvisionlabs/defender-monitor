// Owner-reported dimensions in millimeters; see README.md for methods and
// remaining uncertainties. These are layout inputs, not fit tolerances.
// Flange distances use its OUTER edges, not the raised front panel rim.
shaft_diameter = 4.1;
head_diameter = 8.1;
head_top_gap = 7.1;
head_right_gap = 6.3;
head_left_lip_gap = 6.0;
head_bottom_lip_gap = 4.9;
// Approximate screw-seat face to the machine behind the flange. Guide depth
// is a separate prototype choice and must stop short of that machine.
flange_depth = 23;
flange_flat_border = 20;
// Outside the flange edges is unobstructed 25 mm from the corner; extending
// face contacts that far would meet the bevel instead of the flat border.
flange_outer_guide_offset = 25;

// Rectangle enclosing the whole three-character window and both LED lenses.
// Width/height, button gap, and face step are approximate owner measurements.
indicator_top = 51;
indicator_right = 55;
indicator_width = 39;
indicator_height = 33;
power_gap_below_indicators = 7;
panel_face_above_screw_seat = 24;

// Initial gross stack envelope, not PCB/retaining-rim fit dimensions.
stack_width = 43;
stack_height = 43;
lens_to_screen_front = 28.7;
// Look at CAMERA SIDE with USB down; the installed front view mirrors X.
lens_from_camera_side_left = 20.2;
lens_from_camera_side_top = 40.4;

// Owner describes nut-shaped mounting bosses: 2.5 mm usable depth works.
// The opening is only estimated at about 2 mm; determine fit with the gauge.
display_boss_usable_depth = 2.5;
display_boss_opening_estimate = 2.0;
// Owner selected the nominal 1.6 mm gauge pin; not a measured bore diameter.
display_trial_pin_diameter = 1.6;
display_screen_to_boss_face = 8.4;

// Nominal J6/J7/J8 centers shared by the official v1.0/v1.1 Eagle boards.
// Native PCB X/Y, not yet registered to the owner's USB-down view. References
// and archive hashes are in README.md. Owner confirms the three-pin tray fits,
// seats in the recess, and rotates without interference on the actual stack.
display_mount_centers = [[11.811, -15.621], [-11.811, -15.621], [0, 19.431]];
