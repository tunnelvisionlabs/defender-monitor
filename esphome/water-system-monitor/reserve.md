# Water reserve forecasts

## Time to empty

Read **Defender Time to Empty** in minutes alongside **Defender Forecast
Status**. The [tank package](tank.yaml) calculates both locally from the latest
[Available Water](../README.md#tank-volume), signed
[Tank Net Discharge](tank-rates.md), and [refill supervision](refill.md). A
steady draw is assumed. Changes in use, pressure, and production can change the
answer. The monitor recalculates from observations, so the duration can hold
steady between reports.

| Status                                    | Meaning                                                                                     |
| ----------------------------------------- | ------------------------------------------------------------------------------------------- |
| `expected_refill`                         | Minutes include a future start and assume the configured production rate.                   |
| `at_current_discharge`                    | Minutes use the measured net loss alone.                                                    |
| `empty`                                   | Zero usable gallons. The duration is zero even without pressure.                            |
| `approximately_balanced`                  | Net flow during a confirmed run or after the assumed start is within the balance tolerance. |
| `no_projected_depletion`                  | The measured rate shows no net loss.                                                        |
| `no_projected_depletion_if_refill_starts` | Expected production would cover the draw if the unit starts in time.                        |
| `no_recent_level_change`                  | Quiet idle supplies a display zero without a measured rate.                                 |
| `establishing_estimate`                   | More level changes are needed for a current rate.                                           |
| `source_unavailable`                      | A required setting, level, or pressure phase is unavailable.                                |

Only the first three statuses have a number. A blank clears any earlier
duration. A forecast does not control the equipment or change an alarm timer.

### Expected operation

Configure the full and start levels for the installation. With a verified idle
draw of 5 US gal/min and 60 gal available, it takes 4 minutes to reach a 40 gal
start. **Defender Production Rate** at 3 gal/min then leaves 2 gal/min of net
loss. The remaining 40 gal last another 20 minutes, for 24 minutes total.

During an ordinary pending start, **Defender Expected Start Delay** replaces the
wait to reach the start level, even after a small upward correction. This
setting defaults to 15 seconds from each evaluation and accepts 0–600 whole
seconds. At 40 gal in the example that gives 0.25 minutes of draw followed by
38.75 / 2 minutes, or 19.625 minutes total. If the water would run out by the
assumed start, the monitor uses only the current draw.

**Defender Forecast Balance Tolerance** defaults to 0.30 US gal/min. Enter 0–1
in 0.05 increments. Both edges count as balanced. Zero disables the band. Both
forecast settings persist on the monitor. Changes recalculate from the same
evidence without extending the rate's lifetime.

### Measured operation

A running refill already contributes to measured flow. A net loss of 2 gal/min
with 60 gal remaining gives 30 minutes. The balance band applies to measured
flow only during confirmed running. Startup, an engagement dip, a retry, a
shutdown pause, a flush, an interruption, or an overdue refill can still give a
duration from a supported draw. The same applies to a rate spanning a pressure
transition or an unresolved idle history. For example, a failed refill at 60 gal
and 5 gal/min gives 12 minutes. A prior filling trend ends at shutdown.

## Time to empty without refill

Read **Defender Time to Empty Without Refill** with **Defender Forecast Status
Without Refill**. This duration assumes all production stops now and household
use continues. It never assumes a future start.

When the unit is off, a measured draw from that off interval supplies the
consumption rate. This includes an ordinary pending start and a confirmed low
return after the refill is overdue. Even 0.10 gal/min counts. At 60 gal that
gives 600 minutes. A negative off-state rate cannot establish demand.

During a confirmed run the monitor uses
[Estimated Water Demand](tank-rates.md#estimated-water-demand) before the
display's zero allowance. For example, a tank gaining 1 gal/min with assumed
production of 3 gal/min still supplies 2 gal/min to the household. The primary
forecast shows no projected depletion, while 60 gal would last 30 minutes
without refill. Production is an assumption and a change in actual output can
change this estimate.

| Status                   | Meaning                                                                                                     |
| ------------------------ | ----------------------------------------------------------------------------------------------------------- |
| `depleting`              | Minutes equal available gallons divided by supported positive consumption.                                  |
| `empty`                  | Zero usable gallons and zero minutes.                                                                       |
| `no_projected_depletion` | The supported draw or inferred demand is zero.                                                              |
| `approximately_balanced` | A nonzero running residual lies within the larger of production uncertainty and forecast balance tolerance. |
| `demand_uncertain`       | Consumption is unsupported, including a negative residual beyond production uncertainty.                    |
| `no_recent_level_change` | Quiet idle has no measured rate.                                                                            |
| `establishing_estimate`  | The current interval needs more evidence.                                                                   |
| `source_unavailable`     | A required input is missing.                                                                                |

Only `depleting` and `empty` have a duration. During startup, a retry,
interruption grace, a shutdown pause, or a flush, the primary forecast can still
show minutes while consumption is uncertain. A rate spanning a transition cannot
supply this second duration. Running demand needs a fit beginning at or after
engagement on the current attempt. An unresolved off-state history also leaves
demand uncertain.

## Comparing the forecasts in Home Assistant

Open the Water System Monitor device page. Add these two pairs beside the
existing calculator on a dashboard. Match the names on the device page to the
ESPHome IDs below. Home Assistant can assign a different entity ID.

| Question                          | Minutes                                 | Explanation                               |
| --------------------------------- | --------------------------------------- | ----------------------------------------- |
| How long with expected operation? | `defender_time_to_empty`                | `defender_forecast_status`                |
| How long if production stops now? | `defender_time_to_empty_without_refill` | `defender_forecast_status_without_refill` |

Compare at the same draw, water level, and operating phase. Allow updates to
arrive separately. A status can stay unchanged as minutes change. Compare
through a normal start and after reconnecting. The device keeps calculating
while disconnected. On reconnect the client reads the current states, including
cleared durations. No recorder history or client-side calculations are required.

**Watch for lag after a change in use.** In one
[simulated draw](reserve-replay.md), the no-refill forecast briefly showed 1,555
minutes when only 15.5 minutes remained at the new rate. Check the rate method
and window before relying on a long duration. Keep refill alarms separate from
these estimates.

For a reserve alert, choose the question first. For example, an alert about
running out if production fails should use the second pair. Require a current
numeric duration and the corresponding finite status, or handle verified empty
explicitly. Wait for the pair to settle and never coerce an unknown duration to
zero. Keep the new notification disabled during comparison. Disable the old
notification before enabling its replacement.
