# Sustained water loss

The [tank package](tank.yaml) measures net loss over hours of quiet operation.
It cannot identify a particular fixture, valve, or cause. A steady small draw
can look like background loss. The calculation has no effect on refill alarms,
short-term demand, or either [reserve forecast](reserve.md).

## Reading a retained result

**Sustained Water Loss** is the last confirmed loss in US gal/h. Before the
first confirmation it is unknown. A confirmed zero means the level stayed within
the calibrated resolution. It cannot rule out smaller losses.

**Sustained Water Loss Confirmation Age** counts whole minutes since the
qualifying window ended. A fresh confirmation resets age to zero even when the
displayed rate stays the same. The rate remains visible through a draw, refill,
or sensor outage while its age increases. For example, if a 0.300 gal/h
confirmation was followed by an interruption, a refill 25 minutes later can show
0.300 gal/h at age 25 with no active window.

A positive rate replaces another positive reading when the difference over the
fitted hours amounts to at least one calibrated millimetre. For a 0.110 gal
increment, a two-hour fit of 0.350 gal/h keeps a displayed 0.300. A fit of 0.355
gal/h reaches the boundary and replaces it. Changes to or from a verified zero
take effect immediately.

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

The window and confirmation age are independent. An active window can be
collecting fresh evidence while the display still shows an older rate. Changing
the tank geometry clears both the observation period and the retained result.

## Saving and restoring a reading

The device queues the first result and each rate change for buffered storage
outside startup and shutdown pressure captures. Reconfirming the same rate can
save a newer timestamp at most once per hour, including after the quiet period
has ended. The monitor keeps the newest pending confirmation and alternates
between two checksummed 28-byte records. It never saves individual snapshots, a
partial window, or age ticks.

On reboot the latest compatible complete record restores the rate. A power cut
can lose a queued change or leave the previous timestamp. With normal saves the
restored time can lag the last confirmation by up to one hour plus capture and
flash delays.

Age advances from local uptime. Home Assistant time can date an undated
confirmation later in the same boot. After reboot, age stays unknown until the
device has both a saved confirmation time and a reliable current time at least
that late, or until a new confirmation. Once established, age continues through
clock corrections and client disconnects.

## How a rate qualifies

After at least two hours the monitor checks the most recent two hours first. A
range within one radar millimetre supports zero, even after an earlier decline.
The one-millimetre volume equals Tank Volume per Inch divided by 25.4. For
example, at 2.794 gal/in that is 0.110 gal. Snapshots store five decimal places
in gallons. The flat-level test rounds the one-millimetre limit up to that
precision because rounding the two levels separately can widen their recorded
difference. At 2.7888 gal/in, a one-millimetre change can appear as 0.10979 or
0.10980 gal. Both qualify for zero, while 0.10981 gal does not. This allowance
applies only to the flat-level test.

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
