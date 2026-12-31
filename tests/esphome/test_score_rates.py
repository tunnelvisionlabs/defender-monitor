"""Boundary checks for the offline comparison scorer."""

import unittest

from score_rates import Scores, clock_matches


class RateScoringTests(unittest.TestCase):
    def test_a_gap_restarts_dwell_and_delays_are_relative_to_different_events(self):
        rows = []
        for t in range(31, 61):
            rows.append(dict(t=t, reason="no_crossing", change_s="30.3", first_report_s="33",
                             reference_gpm="-3", primary_gpm="nan" if t == 45 else "-3",
                             primary_demand="nan" if t == 45 else "0", reference_min="nan",
                             reference_status="no_projected_depletion", primary_min="nan",
                             primary_status="no_projected_depletion" if t > 45 else "establishing_estimate",
                             reference_no_refill_min="nan", primary_no_refill_min="nan",
                             reference_no_refill_status="no_projected_depletion",
                             primary_no_refill_status="approximately_balanced"))
        scores = Scores()
        scores.add(rows, "primary")
        result = scores.summary()
        self.assertEqual(result["flow_from_change_s"], 15.7)
        self.assertEqual(result["clock_from_report_s"], 13)
        self.assertEqual(result["no_refill_failed"], 1)
        self.assertEqual(result["missing"], 1)
        self.assertEqual(result["unknown_demand"], 1)
        self.assertEqual(result["false_demand"], 0)

    def test_nonfinite_status_must_match_and_clear_an_old_duration(self):
        row = dict(reference_min="nan", reference_status="approximately_balanced",
                   primary_min="30", primary_status="approximately_balanced")
        self.assertFalse(clock_matches(row, "primary", ""))
        row["primary_min"] = "nan"
        self.assertTrue(clock_matches(row, "primary", ""))

    def test_a_finite_clock_must_be_within_fifteen_percent(self):
        for actual, expected in [("nan", False), ("17", True), ("23", True), ("23.01", False)]:
            row = dict(reference_min="20", primary_min=actual)
            self.assertEqual(clock_matches(row, "primary", ""), expected)


if __name__ == "__main__":
    unittest.main()
