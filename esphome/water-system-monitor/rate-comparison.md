# Comparing tank rates offline

**A smoother rate can delay a warning.** In the fictional radar sweep, a
distance-based hybrid cut the variation during steady refill. When a fast refill
slowed, the hybrid took about 70 seconds to track the new rate. The
[monitor's primary estimate](tank-rates.md) took about 36 seconds. The two
alternative rates run only in the host comparison. They have no effect on
entities or alarms. The comparison uses the monitor's
[reserve forecasts](reserve.md) for each candidate.

## Reproduce the comparison

After the [host build](../README.md#build-and-test-without-a-device), run these
commands from the repository root with PowerShell 7 and Python. The scripts use
the standard library. Generated files stay under `.cache/`.

```powershell
.cache/wm-host/rate_comparison_tests --trace > .cache/rate-trace.csv
python tests/esphome/score_rates.py .cache/rate-trace.csv > .cache/rate-scores.csv
python tests/esphome/plot_rates.py .cache/rate-trace.csv .cache/rates.svg
python tests/esphome/test_score_rates.py
```

Open `rates.svg` to see the reference and all three rates. Gaps mean missing
estimates. Use `--period 0 --offset 2.9` on the plotting command for clean
frames and the latest change. The default plot uses a 6.6 s ripple and zero
offset. The trace includes each one-second evaluation, actual report times,
volumes, method, span, age, evidence, demand, and both status/duration pairs.
Filter by `case`, `period_s`, and `change_s` for one run. The score file groups
offsets by period and also pools the seven ripple periods under `ripple`.

## What the estimates use

- **Primary** runs the production estimator on the observed volume. Only the
  clean reference sees the underlying trajectory.
- **Distance only** times the latest 41 mm of travel, or 4.10 US gal at 2.54
  gal/in. It walks the primary's retained points backward from the same live
  nonzero endpoint, interpolates the crossing, and uses its own interval for
  pressure qualification. Travel must take 20–90 s with an interior point, no
  gap over 20 s, no retreat over 0.33 gal, and at least 0.10 gal of progress in
  the latest 20 s. A +5 gal/min draw takes 49.2 s, a −3 fill takes 82 s, and a
  +2 draw is too slow.
- **Hybrid** uses the primary unless distance qualifies. For spans over 40 s it
  also rejects distance when the last two 20 s intervals both covered at most
  60% or both at least 140% of their expected travel. The trace's `reason`
  records `selected`, `veto`, or the first failed check. A veto keeps the
  distance-only result visible. No crossing outlives its primary evidence.

### A slowdown exposes the cost

With production running, net loss drops from 5.4 to 1.2 gal/min at 60 s. The
hybrid still includes faster travel at 95 s. Five seconds later both recent
intervals have covered only 0.40 gal each, triggering the veto.

| Time (s) | Primary | Distance | Hybrid | Primary minutes | Hybrid minutes | Hybrid minutes without refill |
| -------: | ------: | -------: | -----: | --------------: | -------------: | ----------------------------: |
|       95 |     1.2 |   3.3802 | 3.3802 |           61.58 |          21.86 |                         11.58 |
|      100 |     1.2 |   3.2087 |    1.2 |           61.50 |          61.50 |                         17.57 |

The opposite result occurs with an error constructed to repeat once per 4.10
gal. Add a sine wave to exact five-second volume observations starting at 80
gal. With a +5 draw and 0.57 gal amplitude, the sum of absolute rate errors
falls from 16.8130 to 0.2851. With a −3.2 fill and 0.34 gal amplitude it falls
from 13.7078 to 0.0621. Both use all 17 points from 100 through 180 s at
five-second intervals. Both clean ramps give zero error there. Matching the
period to the travel distance makes these especially favorable examples.

## Radar results

The replay feeds 10 Hz, millimetre-quantized frames through the reader,
pressurized reporting gate, and tank calibration. It holds Running throughout. A
0.5 mm/s decrease in distance represents a 3 gal/min refill with no use. Steps
change distance slopes from −1.5 to −0.5, −0.5 to +2.5, or +2 to 0 mm/s. Each
starts between 30 and 32.9 s in 0.1 s increments. Runs end at 150 s. Compare
clean frames with ±4 mm sinusoidal ripple at periods of 1.7, 2, 2.6, 3.9, 5.2,
6.6, and 8 s. Adjacent three-second blends share a block. Counts describe
elapsed time and timing scenarios. These observations are correlated.

### No-use refill with ripple

Across 1,057 seconds in seven runs, distance was eligible and selected for 454
seconds. Apparent use counts seconds with positive estimated demand. Missing
demand also includes implausibly fast measured fills.

| Method        | Mean absolute error | Steady error SD | Missing rate (s) | Apparent use (s) | Missing demand (s) |
| ------------- | ------------------: | --------------: | ---------------: | ---------------: | -----------------: |
| Primary       |             0.08558 |         0.09924 |              147 |               63 |                159 |
| Distance only |             0.04610 |         0.05633 |              603 |                0 |                603 |
| Hybrid        |             0.08138 |         0.05633 |              147 |               51 |                153 |

Errors are in US gal/min. Mean absolute error covers available seconds from the
change onward, including transients. Standard deviation uses signed errors in
the last 30 seconds of each run, pooled by group. Read both with missing
seconds. In the clean refill neither primary nor hybrid showed any false demand,
and the primary had the smaller steady deviation.

### Response to a change

Settling starts at the first of 15 consecutive one-second ticks within 15% of
the reference, with a 0.10 gal/min minimum allowance for flow. Missing results
interrupt the streak. The table shows median flow settling times among
successful runs, first from the true step and then from the first filtered
report that differs from a replay continuing the old slope with identical
ripple. For a steady run the origins are startup and the first subsequent
report. The scorer counts a failed run when no complete streak occurs by the
end.

| Change                  | Primary (s) | Hybrid (s) | Failed for each |
| ----------------------- | ----------: | ---------: | --------------: |
| Slower fill, clean      |  34.55 / 33 | 69.95 / 69 |         0 of 30 |
| Slower fill, ripple     |  36.05 / 33 | 69.90 / 69 |        0 of 210 |
| Reversal, ripple        |  34.60 / 33 | 34.60 / 33 |        0 of 210 |
| Running balance, clean  |           — |          — |        30 of 30 |
| Running balance, ripple |  99.55 / 99 | 99.55 / 99 |      158 of 210 |

At clean running balance the last draw expires and a flat level supplies no new
slope. Both methods lack a rate for 2,439 of 3,573 scored seconds. In the
separate verified idle stop, the display reaches quiet zero after 31 s. A slow
+0.10 gal/min draw settles after 60 s with the primary and hybrid. Distance
alone never qualifies for that draw.

### Separate clocks

All candidates use the same reported gallons and the same fictional settings.
The clean reference uses true gallons. The primary clock divides gallons by net
loss while running. In verified idle it models a start at 40 gal and credits 3
gal/min only after that point. The no-refill clock divides by supported
household demand, including assumed production exactly once during a run. Both
the balance and production allowances are 0.30 gal/min. The
[offline fixture](../../tests/esphome/rate_forecast.h) supplies these settings
to the [device calculations](reserve_forecast.h).

Each clock has its own 15-tick test. Finite answers must be within 15% of
reference minutes. Otherwise the status must match and minutes must be absent.
For example, a tiny nonzero residual can display as zero demand yet give
`approximately_balanced` instead of `no_projected_depletion` without refill.

- In the slower fill with ripple, the primary clock correctly shows no depletion
  before and after the step. Its median settling time from the first affected
  report is −1 s because the correct status was already present. The no-refill
  clock fails to settle in 183 of 210 primary runs and all 210 hybrid runs.
- At reversal with ripple, both primary and hybrid settle in a median 34.8 s for
  the primary clock and 34.7 s without refill, measured from the step. Distance
  alone is missing for 24,954 of 25,011 seconds and neither of its clocks
  settles in any of the 210 runs.
- At running balance with ripple, the primary clock fails to settle in 23 of 210
  runs for both methods. The no-refill clock settles in all 210 runs.

These synthetic results characterize the chosen scale, ripple, and timing. They
cannot establish accuracy at an installation.
