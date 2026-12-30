# Tank rates

**Tank Net Discharge** measures the change in
[Available Water](../README.md#tank-volume) in US gal/min. Positive means
drawdown and negative means filling. The local estimator sees the same unrounded
calibrated levels as the volume calculation. A draw and a refill can occur
together. The rate describes their net effect.

## Estimated Water Demand

During sustained running, **Estimated Water Demand** adds expected production
once to signed discharge. A net loss of 1 US gal/min with 3 gal/min production
implies 4 gal/min of household use. **Defender Production Assumed** is on even
when the estimate rounds to zero. Pressure cannot prove how much water is
produced. A loss of 4 could mean demand of 7 with normal production or demand of
4 if production actually failed.

The two editable settings below use US gal/min in 0.05 increments. The monitor
restores valid saved values independently, rejects invalid edits, and applies
changes without renewing a measurement.

| Setting                         | Initial |      Range | Meaning                                    |
| ------------------------------- | ------: | ---------: | ------------------------------------------ |
| Defender Production Rate        |    3.00 | 0.05–30.00 | Expected production during a confirmed run |
| Defender Production Uncertainty |    0.30 |     0–1.00 | Allowance around zero for inferred demand  |

The monitor rounds the sum to six decimals. Within the allowance, inclusive, it
shows zero. Below the negative limit it clears both demand and the flag. Both
are also unknown during startup, shutdown, flushing, unresolved interruption
grace, sensor loss, and any interval spanning a phase change. The first
supporting level must be at or after engagement on the current attempt. A retry
needs its own evidence.

With verified off-state history, a fresh nonnegative off-only fit gives direct
demand, with the flag off and no production allowance. This includes an ordinary
pending start or a latched overdue request after low return. Verified quiet idle
can also show zero with the flag off. The package currently lacks refill
supervision, so it withholds both off-state results. Tank Net Discharge remains
available whenever the measured trend qualifies.

## Reading the diagnostics

- **Defender Rate Measurement Window** is the elapsed time in seconds from the
  first to last supporting level. **Defender Rate Age** is seconds since that
  last level. A repeated level or pressure change cannot renew the fit.
- **Defender Rate Evidence** reports `current_phase`, `crosses_transition`, or
  `phase_unknown` for a measurement. A valid draw can survive a pressure change.
  Startup engagement and its confirmed run share one interval. Shutdown,
  failure, and return to idle retire a filling estimate.
- Without a measurement, missing calibration or level gives
  `source_unavailable`. Otherwise `collecting` means more evidence is needed.
  Both use method `no_estimate`. A measured zero has a window and an age.
- The estimator also accepts a verified idle signal with no outstanding request
  or unresolved cycle. Only then can it show `quiet_idle`, a display zero
  without a window or age, after more than 120 s without movement or more than
  30 s after a stopped draw whose points have all expired. The package currently
  lacks refill supervision, so pressure alone leaves this signal unverified and
  the display zero unavailable.

## How the method is chosen

The monitor evaluates pressure and level events locally and checks expiry every
second. It records only distinct levels and keeps up to 64 points, normally
spaced at least 5 s apart with a live endpoint. Geometry edits, lost radar
support, backward time, and evaluation gaps longer than 150 s reset the fit. A
change more than 360 s after the last point starts a new series. An unchanged
supported level can remain valid throughout.

**Defender Rate Estimation Method** identifies the calculation.

| Method     | Interpretation                                                                                                                                                                                                                      |
| ---------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `recent`   | Median of pair slopes at least 5 s apart. Requires at least three points over 20 s, at least 0.30 gal of travel, and an interior reading to rule out one jump. Uses the last 45 s or up to four points within 90 s for sparse data. |
| `steady`   | A regression over up to 90 s, spanning at least 60 s, that agrees with a new recent estimate within 0.08 gal/min and has the same sign.                                                                                             |
| `extended` | A slower regression over up to 300 s, with three older anchors available while off. It requires a 60 s span. Magnitudes up to 0.03 gal/min count as measured balance.                                                               |

Recent and steady fits expire after the time for 0.33 gal of travel at the
recent rate, limited to 30–120 s. Extended fits last 120 s. Age equal to the
limit is still valid. A delayed upward correction while off cannot renew a draw.
A supported reversal can shorten the recent window. A new pressure interval uses
its own history once three observations span at least 20 s.

## Clean response checks

Run `.cache/wm-host/rate_radar_tests` after the
[host build](../README.md#build-and-test-without-a-device). These synthetic
cases use exact volumes every 5 s. Settling is the first second of a sustained
15 s within 15% or 0.10 gal/min of the target, whichever is larger. The
population standard deviation of error includes the transient and excludes
missing seconds over the first 120 s. The stop fixture supplies verified quiet
eligibility.

| Change in US gal/min | Settling (s) | Error SD (gal/min) | Missing (s) |
| -------------------- | -----------: | -----------------: | ----------: |
| Rest to +3           |           20 |                  0 |          20 |
| +3 to +0.9           |           35 |             0.7631 |           0 |
| Rest to −1.5         |           20 |                  0 |          20 |
| +3 to stop           |           31 |             1.3132 |           0 |
| +3 to −1.5           |           20 |             1.6057 |           0 |

The separate radar replay uses 10 Hz input and checks fractional pressurized
reports, calibration changes, isolated misses, and 16, 18, and 33 s losses of
support. Physical response and Home Assistant delivery remain unmeasured.

The [offline rate comparison](rate-comparison.md) shows observed delays, false
demand, and missing readings on fictional traces with and without ripple.
