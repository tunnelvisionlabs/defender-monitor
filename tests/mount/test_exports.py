"""Check real OpenSCAD binary STL exports; no printer or private-file access."""
from collections import Counter, defaultdict
import math
from pathlib import Path
import struct
import unittest

EXPORTS = Path(__file__).resolve().parents[2] / "hardware/mount/exports"


def triangle_faces(path):
    data = path.read_bytes()
    count, = struct.unpack_from("<I", data, 80)
    assert len(data) == 84 + 50 * count, "Incomplete binary STL"
    faces = []
    for offset in range(84, len(data), 50):
        raw = struct.unpack_from("<12fH", data, offset)
        face = tuple(tuple(raw[i:i + 3]) for i in (3, 6, 9))
        assert all(math.isfinite(v) for p in face for v in p)
        faces.append(face)
    return faces


def closed_parts(path):
    faces, vertices = triangle_faces(path), set()
    edges, directions = Counter(), Counter()
    adjacency = defaultdict(set)
    for a, b, c in faces:
        vertices.update((a, b, c))
        for p, q in ((a, b), (b, c), (c, a)):
            edge = tuple(sorted((p, q)))
            edges[edge] += 1
            directions[edge] += 1 if p < q else -1
            adjacency[p].add(q)
            adjacency[q].add(p)
    assert vertices and all(n == 2 for n in edges.values()), "Open or nonmanifold mesh"
    assert all(n == 0 for n in directions.values()), "Inconsistent face winding"
    parts, remaining = [], set(vertices)
    while remaining:
        pending, part = [next(iter(remaining))], set()
        while pending:
            p = pending.pop()
            if p in part:
                continue
            part.add(p)
            pending.extend(adjacency[p] - part)
        remaining -= part
        volume = sum(
            (a[0] * (b[1] * c[2] - b[2] * c[1]) +
             a[1] * (b[2] * c[0] - b[0] * c[2]) +
             a[2] * (b[0] * c[1] - b[1] * c[0])) / 6
            for a, b, c in faces if a in part)
        assert volume > 0, "Empty or inverted solid"
        parts.append(part)
    return sorted(parts, key=lambda p: min(v[0] for v in p))


class MountExportTests(unittest.TestCase):
    def test_fork_trials_are_single_closed_parts_within_the_tab_thickness(self):
        for width in ("4p3", "4p5", "4p7"):
            with self.subTest(slot=width):
                parts = closed_parts(EXPORTS / ("fork-fit-" + width + ".stl"))
                self.assertEqual(len(parts), 1)
                self.assertAlmostEqual(min(p[2] for p in parts[0]), 0, places=5)
                self.assertAlmostEqual(max(p[2] for p in parts[0]), 1, places=5)

    def test_each_pin_and_handle_form_one_piece_from_the_base_to_the_tip(self):
        parts = closed_parts(EXPORTS / "pin-fit.stl")
        # Coplanar joins produced tiny detached seams in OpenSCAD 2021.01 even
        # though the preview looked sound. Each key must span floor to pin tip.
        self.assertEqual(len(parts), 5)
        for part in parts:
            self.assertAlmostEqual(min(p[2] for p in part), 0, places=5)
            self.assertAlmostEqual(max(p[2] for p in part), 3.2, places=5)

    def test_pin_trials_have_the_chosen_functional_diameters_above_the_handles(self):
        parts = closed_parts(EXPORTS / "pin-fit.stl")
        self.assertEqual(len(parts), 5)
        for part, diameter in zip(parts, (1.2, 1.4, 1.6, 1.8, 2.0)):
            pin = [p for p in part if p[2] > 1.3]
            self.assertTrue(pin)
            self.assertAlmostEqual(max(p[0] for p in pin) - min(p[0] for p in pin), diameter, places=4)
            self.assertAlmostEqual(max(p[1] for p in pin) - min(p[1] for p in pin), diameter, places=4)

    def test_tray_and_seat_are_closed_parts_and_the_print_pair_is_separated(self):
        for name in ("tray-fit-tray.stl", "tray-fit-seat.stl"):
            with self.subTest(file=name):
                parts = closed_parts(EXPORTS / name)
                self.assertEqual(len(parts), 1)
                self.assertAlmostEqual(min(p[2] for p in parts[0]), 0, places=5)
        pair = closed_parts(EXPORTS / "tray-fit-bevel.stl")
        self.assertEqual(len(pair), 2)
        self.assertLess(max(p[0] for p in pair[0]), min(p[0] for p in pair[1]))

    def test_tray_pins_match_the_fitted_diameter_and_nominal_three_hole_pattern(self):
        part, = closed_parts(EXPORTS / "tray-fit-tray.stl")
        centers = ((11.811, -15.621), (-11.811, -15.621), (0, 19.431))
        groups = {center: [] for center in centers}
        for p in part:
            if p[2] <= 2.5:
                continue
            center = min(centers, key=lambda c: math.hypot(p[0] - c[0], p[1] - c[1]))
            self.assertLessEqual(math.hypot(p[0] - center[0], p[1] - center[1]), 0.8001)
            groups[center].append(p)
        for center, points in groups.items():
            self.assertTrue(points)
            for axis in (0, 1):
                low, high = min(p[axis] for p in points), max(p[axis] for p in points)
                self.assertAlmostEqual((low + high) / 2, center[axis], places=4)
                self.assertAlmostEqual(high - low, 1.6, places=4)
            self.assertAlmostEqual(max(p[2] for p in points) - 2.4, 2.0, places=4)

    def test_matching_bevels_locate_the_tray_at_its_original_front_depth(self):
        tray, = closed_parts(EXPORTS / "tray-fit-tray.stl")
        printed_seat, = closed_parts(EXPORTS / "tray-fit-seat.stl")
        seat = [(x, -y, 4.2 - z) for x, y, z in printed_seat]
        rear_radius = max(math.hypot(x, y) for x, y, z in tray if abs(z) < 0.0001)
        self.assertAlmostEqual(rear_radius, 23.3, places=4)
        tray_bevel_top = min(z for x, y, z in tray if abs(math.hypot(x, y) - 25) < 0.0001)
        self.assertAlmostEqual(tray_bevel_top, 1.7, places=4)
        self.assertAlmostEqual(25 - rear_radius, tray_bevel_top, places=4)
        seat_bevel_bottom = max(z for x, y, z in seat if abs(math.hypot(x, y) - 23.5) < 0.0001)
        seat_bevel_top = min(z for x, y, z in seat if abs(math.hypot(x, y) - 25.2) < 0.0001)
        self.assertAlmostEqual(seat_bevel_bottom, 1.8, places=4)
        self.assertAlmostEqual(seat_bevel_top, 3.5, places=4)
        self.assertAlmostEqual(seat_bevel_top - seat_bevel_bottom, 25.2 - 23.5, places=4)
        # At the tray's 25 mm radius, the carrier cone fixes depth without
        # adding clearance to that bearing cone (which would change its seat).
        seated_front = seat_bevel_top - 0.2 + (2.4 - tray_bevel_top)
        self.assertAlmostEqual(seated_front, 4.0, places=4)
        self.assertAlmostEqual(4.2 - seated_front, 0.2, places=4)

    def test_both_printed_circular_interfaces_have_no_overhang_steeper_than_45_degrees(self):
        for name in ("tray-fit-tray.stl", "tray-fit-seat.stl"):
            slopes = []
            for a, b, c in triangle_faces(EXPORTS / name):
                # Check the circular mating region. The small reference-mark
                # engraving is outside it and can bridge independently.
                if not all(23 <= math.hypot(x, y) <= 25.3 for x, y, z in (a, b, c)):
                    continue
                u = [b[i] - a[i] for i in range(3)]
                v = [c[i] - a[i] for i in range(3)]
                nx, ny, nz = (u[1] * v[2] - u[2] * v[1],
                              u[2] * v[0] - u[0] * v[2],
                              u[0] * v[1] - u[1] * v[0])
                if nz >= -0.000001 or max(a[2], b[2], c[2]) < 0.0001:
                    continue
                horizontal = math.hypot(nx, ny)
                self.assertGreater(horizontal, 0, "Unsupported square ledge above the bed")
                slopes.append(-nz / horizontal)
            self.assertTrue(slopes, name)
            self.assertTrue(all(slope <= 1.0001 for slope in slopes), name)
            self.assertTrue(any(slope >= 0.99 for slope in slopes), name)

    def test_anchor_guides_stop_before_the_machine_and_clear_the_flange_body(self):
        part, = closed_parts(EXPORTS / "anchor-fit.stl")
        self.assertAlmostEqual(min(p[2] for p in part), 0, places=5)
        self.assertAlmostEqual(max(p[2] for p in part), 24, places=5)
        # Undo the exported front-face-down print orientation. The flange fills
        # X/Y <= 0 behind Z=0; a guide in that region would collide with it.
        installed = [(x, -y, 4 - z) for x, y, z in part]
        rear = [p for p in installed if p[2] < -0.01]
        self.assertTrue(rear)
        self.assertAlmostEqual(min(p[2] for p in rear), -20, places=5)
        self.assertGreater(23 + min(p[2] for p in rear), 0)
        self.assertTrue(all(x >= 0.099 or y >= 0.099 for x, y, z in rear))
        self.assertTrue(any(x < -22 and y > 0 for x, y, z in rear))
        self.assertTrue(any(y < -22 and x > 0 for x, y, z in rear))
        # Face contacts beyond the reported 20 mm border meet the bevel.
        face = [p for p in installed if abs(p[2]) < 0.0001 and p[0] < 0 and p[1] < 0]
        self.assertTrue(face)
        self.assertTrue(all(x >= -20 and y >= -20 for x, y, z in face))

    def test_anchor_leaves_only_the_one_millimeter_tab_beneath_the_head(self):
        part, = closed_parts(EXPORTS / "anchor-fit.stl")
        installed = [(x, -y, 4 - z) for x, y, z in part]
        head_overlap = [p for p in installed
                        if math.hypot(p[0] + 10.35, p[1] + 11.15) < 4.05]
        self.assertTrue(head_overlap)
        self.assertAlmostEqual(min(p[2] for p in head_overlap), 0, places=5)
        self.assertAlmostEqual(max(p[2] for p in head_overlap), 1, places=5)

    def test_full_carrier_is_one_closed_grounded_part_with_rear_guides(self):
        part, = closed_parts(EXPORTS / "carrier.stl")
        self.assertAlmostEqual(min(p[2] for p in part), 0, places=4)
        self.assertAlmostEqual(max(p[2] for p in part), 105, places=4)

    def test_carrier_clears_the_viewing_prism_and_stays_above_the_power_button(self):
        # This entire rectangular prism encloses every straight ray from the
        # measured target rectangle to the nominal lens axis. Separating each
        # triangle's bounding box proves clearance without assuming camera FOV.
        bounds = ((-94, -55), (-84, -51), (24, 64.5))
        for face in triangle_faces(EXPORTS / "carrier.stl"):
            installed = [(x, -y, 85 - z) for x, y, z in face]
            self.assertTrue(all(p[1] > -91 for p in installed))
            self.assertTrue(any(
                max(p[axis] for p in installed) < low or
                min(p[axis] for p in installed) > high
                for axis, (low, high) in enumerate(bounds)
            ), "Carrier triangle enters the required viewing prism")

    def test_carrier_rests_meet_the_panel_and_low_geometry_avoids_the_bevel(self):
        part, = closed_parts(EXPORTS / "carrier.stl")
        installed = [(x, -y, 85 - z) for x, y, z in part]
        low = [p for p in installed if p[2] < 23.999 and p[0] < 0 and p[1] < 0]
        self.assertTrue(low)
        self.assertTrue(all(x >= -20 and y >= -20 for x, y, z in low))
        for center_x in (-103.2, -48.4):
            contact = [p for p in installed if abs(p[2] - 24) < 0.0001
                       and abs(p[0] - center_x) <= 4.0001]
            self.assertTrue(contact)
            for axis, center in ((0, center_x), (1, -45)):
                self.assertAlmostEqual(min(p[axis] for p in contact), center - 4, places=4)
                self.assertAlmostEqual(max(p[axis] for p in contact), center + 4, places=4)

    def test_carrier_uses_the_matching_cone_and_preserves_nominal_optical_spacing(self):
        part, = closed_parts(EXPORTS / "carrier.stl")
        installed = [(x, -y, 85 - z) for x, y, z in part]
        pocket = [p for p in installed
                  if abs(math.hypot(p[0] + 75.8, p[1] + 48.6) - 25.2) < 0.0001
                  and p[2] >= 82.3999]
        self.assertTrue(pocket)
        cone_top = min(p[2] for p in pocket)
        front = max(p[2] for p in pocket)
        self.assertAlmostEqual(cone_top, 84.3, places=4)
        self.assertAlmostEqual(front, 85, places=4)
        throat_top = max(z for x, y, z in installed
                         if abs(math.hypot(x + 75.8, y + 48.6) - 23.5) < 0.0001)
        self.assertAlmostEqual(throat_top, 82.6, places=4)
        self.assertAlmostEqual(cone_top - throat_top, 1.7, places=4)
        # Reconstruct the tray's front plane from the cone contact and its
        # bevel/top thickness, then use the measured boss/screen/lens depths.
        tray_front = cone_top - 0.2 + (2.4 - 1.7)
        self.assertAlmostEqual(tray_front, 84.8, places=4)
        lens_to_panel = tray_front + 8.4 - 28.7 - 24
        self.assertAlmostEqual(lens_to_panel, 40.5, places=4)
        self.assertTrue(39 <= lens_to_panel <= 42)


if __name__ == "__main__":
    unittest.main()
