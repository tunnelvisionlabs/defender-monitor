# Sustained water loss

The [tank package](tank.yaml) measures net loss over hours of quiet operation.
It cannot identify a particular fixture, valve, or cause. A steady small draw
can look like background loss. The calculation has no effect on refill alarms,
short-term demand, or either [reserve forecast](reserve.md).

## Measurement diagnostics

Configure [tank geometry](../README.md#tank-volume) and
[refill supervision](refill.md). The monitor needs a supported filtered level,
confirmed idle with healthy inlet pressure at or below 15 psi, and a clear
refill state. Unknown history, a request, an interruption, a flush, or a sensor
outage breaks continuity. Losing the Home Assistant connection alone does not
interrupt local observation.

**Sustained Water Loss Measurement Active** turns on with the second snapshot,
normally after five minutes. **Sustained Water Loss Measurement Window** shows
the minutes between the oldest and newest retained snapshots. Both reset when a
window ends. A single snapshot has a zero-minute window.

The monitor checks quiet conditions locally and samples at intervals of at least
five minutes. An unchanged, supported level counts. A gap of more than 450
seconds since the last snapshot starts a new period. A change of 0.40 US gal or
more in either direction from either of the last two snapshots restarts the
window immediately, even between scheduled samples. Rebooting or changing tank
calibration also starts over. Only the newest 49 snapshots within four hours are
retained in RAM.

## How a rate qualifies

After at least two hours the monitor checks the most recent two hours first. A
range within one radar millimetre supports zero, even after an earlier decline.
The one-millimetre volume equals Tank Volume per Inch divided by 25.4. For
example, at 2.794 gal/in that is 0.110 gal. A smaller change can be
indistinguishable from a flat level.

Otherwise the total decline must reach 0.30 gal, with at least two decreases
separated by 30 minutes or more. After a confirmed zero both decreases must
occur after the latest zero confirmation. One step alone cannot qualify. The
monitor fits a line to the retained volumes and actual observation times. Only a
positive net loss rounded to three decimals in US gal/h qualifies. At 0.10 gal/h
a constant loss takes three hours to reach the decline limit. A draw of 0.20 gal
every five minutes reaches the interruption limit over two intervals. These
thresholds depend on observed changes, so radar quantization affects when each
condition is met.

## Measurement example

The [six-hour host replay](../../tests/esphome/loss_window_tests.cpp) uses 80
gal initially and a loss of 0.025 gal every five minutes. The first two-hour
estimate was 0.300 gal/h with exact inputs and 0.293 gal/h with levels rounded
to the nearest 0.110 gal. Over 49 estimates, the largest absolute error from
rounding was 0.010 gal/h and the root mean square error was 0.0026 gal/h. These
results isolate resolution in a fictional tank. Actual radar noise and
installation accuracy remain unmeasured.
