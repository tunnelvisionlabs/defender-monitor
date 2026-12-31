// Shared measured layout, mm. Installed front view: +X right, +Y up, +Z out.
// Outer flange corner at the screw-seat depth is the origin.
include <measurements.scad>

// Placement target, not a measured manufacturing/seating tolerance.
lens_to_panel = 40.5;
assert(lens_to_panel >= 39 && lens_to_panel <= 42);
screw_xy = [-head_right_gap - head_diameter / 2,
            -head_top_gap - head_diameter / 2];
aim_xy = [-indicator_right - indicator_width / 2,
          -indicator_top - indicator_height / 2];
// Rear-view X reflects in the installed front view; vertical offsets do not.
lens_offset_front = [stack_width / 2 - lens_from_camera_side_left,
                     stack_height / 2 - lens_from_camera_side_top];
screen_xy = aim_xy - lens_offset_front;
lens_z = panel_face_above_screw_seat + lens_to_panel;
screen_z = lens_z + lens_to_screen_front;
tray_contact_z = screen_z - display_screen_to_boss_face;
