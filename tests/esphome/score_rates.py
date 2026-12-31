"""Score the one-second CSV from rate_comparison_tests --trace."""

import argparse
import csv
from collections import defaultdict
from itertools import groupby
import math
from pathlib import Path
from statistics import fmean, median, pstdev
import sys


def settled(matches):
    """First tick of a complete 15-sample dwell, never bridge a missing value."""
    streak = 0
    for i, match in enumerate(matches):
        streak = streak + 1 if match else 0
        if streak == 15:
            return i - 14
    return None


def clock_matches(row, key, suffix):
    ref = "reference_" + suffix
    candidate = key + "_" + suffix
    minutes = float(row[candidate + "min"])
    expected = float(row[ref + "min"])
    if math.isfinite(expected):
        return abs(minutes - expected) <= 0.15 * expected
    return math.isnan(minutes) and row[candidate + "status"] == row[ref + "status"]


class Scores:
    def __init__(self):
        self.runs = self.seconds = self.missing = self.selected = self.veto = 0
        self.no_use = self.false_demand = self.unknown_demand = 0
        self.errors, self.steady = [], []
        self.latencies = {name: [] for name in ("flow", "clock", "no_refill")}

    def add(self, rows, key):
        # Only the final step is scored. All pre-step observations still
        # participate in estimation, including any held fit at the change.
        self.runs += 1
        self.seconds += len(rows)
        matches = {name: [] for name in self.latencies}
        for i, row in enumerate(rows):
            self.selected += row["reason"] == "selected"
            self.veto += row["reason"] == "veto"
            q = float(row["reference_gpm"])
            error = float(row[key + "_gpm"]) - q
            if math.isfinite(error):
                self.errors.append(abs(error))
                if i >= len(rows) - 30:
                    self.steady.append(error)
            else:
                self.missing += 1
            if q == -3:
                self.no_use += 1
                demand = float(row[key + "_demand"])
                self.false_demand += demand > 0
                self.unknown_demand += math.isnan(demand)
            matches["flow"].append(abs(error) <= max(0.10, 0.15 * abs(q)))
            matches["clock"].append(clock_matches(row, key, ""))
            matches["no_refill"].append(clock_matches(row, key, "no_refill_"))

        change = float(rows[0]["change_s"])
        first = float(rows[-1]["first_report_s"])
        for name, ticks in matches.items():
            index = settled(ticks)
            if index is not None:
                t = int(rows[index]["t"])
                self.latencies[name].append((t - change, t - first))

    def summary(self):
        result = dict(runs=self.runs, seconds=self.seconds, missing=self.missing,
                      mae=fmean(self.errors) if self.errors else None,
                      steady_sd=pstdev(self.steady) if self.steady else None,
                      selected=self.selected, veto=self.veto, no_use=self.no_use,
                      false_demand=self.false_demand, unknown_demand=self.unknown_demand)
        for name, times in self.latencies.items():
            result[name + "_failed"] = self.runs - len(times)
            for index, suffix in enumerate(("_from_change_s", "_from_report_s")):
                result[name + suffix] = median(t[index] for t in times) if times else None
        return {k: round(v, 5) if isinstance(v, float) else v for k, v in result.items()}


def score(stream):
    totals = defaultdict(Scores)

    def group(row):
        return row["case"], row["period_s"], float(row["change_s"])

    for (case, period, change), run in groupby(csv.DictReader(stream), group):
        rows = [r for r in run if int(r["t"]) >= change]
        if not rows or any(int(r["t"]) != math.ceil(change) + i for i, r in enumerate(rows)):
            raise ValueError(f"Broken one-second grid in {case} at {change}")
        for key in ("primary", "distance", "hybrid"):
            totals[case, period, key].add(rows, key)
            if float(period):
                totals[case, "ripple", key].add(rows, key)

    for (case, period, key), scores in totals.items():
        yield dict(case=case, period_s=period, method=key, **scores.summary())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    args = parser.parse_args()
    with args.trace.open(newline="", encoding="utf-8-sig") as stream:
        results = list(score(stream))
    writer = csv.DictWriter(sys.stdout, results[0].keys(), lineterminator="\n")
    writer.writeheader()
    writer.writerows(results)
