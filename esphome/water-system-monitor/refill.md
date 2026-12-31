# Defender refill supervision

The optional tank package combines [local pressure](startup-capture.md) with
[Available Water](../README.md#tank-volume). It observes the Defender without
controlling it. The ESP32 keeps sampling and making decisions with no Home
Assistant client connected.

## Operating state and outcome

**Defender Operating State** shows `idle`, `starting`, `running`,
`waiting_for_flush`, `flushing`, `fault`, or `unknown`. The engagement dip can
show running before sustained operation qualifies for a production estimate. A
confirmed early collapse or fault surge shows fault immediately, even while the
startup trace is recording. The event time uses the estimated onset. A supported
interruption continues to show fault through a flush or low return. The
independent Pressure Phase shows the underlying sequence.

**Defender Refill Outcome** changes to `in_progress` on each new attempt. At the
first supported shutdown trigger or direct return to idle, the monitor records
the stop time. It includes a supported level stamped in that same millisecond,
even when pressure arrives first. The decision can wait until the next loop to
include that reading. No provisional completion, interruption, or overdue alarm
is published or saved while the decision is pending. The outcome then freezes as
`completed`, `interrupted`, or `unknown`. A later peak or withdrawal during
flushing cannot revise the decision. A confirmed rebound starts flushing, direct
decay skips it, and an unresolved plateau leaves the state unknown. Invalid
pressure hides the current state but retains a decided outcome. Losing level
support alone preserves witnessed pressure progress.

Set **Defender Full Volume** to the normal stop volume in US gallons (0–10,000,
initially 0 for unset). **Defender Full Tolerance** allows a shortfall of 0–100
gal, initially 3. Both use 0.1 gal steps. Valid edits persist locally and apply
to the next attempt. A pressure gap during a numbered attempt preserves its
original full, tolerance, and pressure settings through the endpoint, even if
new observations are needed to confirm filling again. Full must exceed
tolerance.

With full set to 100 and tolerance to 3, two reports at or above 97 gal at least
6 s apart establish completion. This avoids counting adjacent reports that share
a radar averaging block. Otherwise, a latest reading below 97 with another low
at least 6 s earlier indicates interruption. A lone final high leaves the result
unknown. The monitor uses the newest report per elapsed second since engagement
over the last 90 s, requires a report within 6 s of shutdown, and discards
earlier evidence on level loss or recalibration.

When filling is confirmed again after a gap on the same attempt, the original
pressure detector still supplies shutdown and flush timing. The last level
establishing renewed filling can arrive up to and including the shutdown
trigger. Later reports cannot establish or revise that endpoint.

## Power restored during a fill

Before the first idle baseline or witnessed start, sustained pressure above 20
psi and a corroborated gain of at least 0.30 gal over 20–45 s can establish a
running refill. A real intermediate level must support the rise. A single jump,
a falling tank during a flush, or a cached reading cannot qualify. Pressure gaps
over 150 ms, invalid input, and setting changes restart the candidate. Once
recognized, the same shutdown and rebound checks apply, and a direct low return
can end the fill. A gap cannot establish a stop.

While gathering evidence at boot, the monitor keeps up to one second of
continuous pressure history for the shutdown rise. This includes the start of a
multi-step rise. A level at the first qualifying surge can confirm the fill and
freeze its outcome, even if the two readings arrive in separate passes. If
filling is still unconfirmed then, a later level cannot use that surge or its
high plateau to establish a stop.

Both at boot and after a pressure gap, a level measured while pressure is still
above 20 psi can confirm filling even if the next pressure drop reaches the
monitor in the same pass. A level first measured at or after the drop to 20 psi
or below cannot establish that earlier fill. With the default settings, a drop
to 18 psi ends the high-pressure interval and a subsequent return to 7 psi marks
the stop.

This path creates no startup count, capture, or engagement time. Pressure Phase
can remain unknown while the combined state shows running. Demand still requires
witnessed production evidence. Two fresh high readings at least 6 s apart during
confirmed idle can establish a full baseline without attributing a completion to
a past cycle.

## Requests and overdue refills

Set **Defender Start Volume** just below the lowest level at which the float
reliably starts a refill. Allow for observed variation. Use US gallons in 0.1
steps, above zero and below full minus tolerance (maximum 10,000). The initial
zero leaves supervision unconfigured. A change takes effect on the next filtered
observation. **Defender Start Grace** defaults to 120 seconds and **Defender
Interruption Grace** to 20 seconds. Both accept 1–3,600 whole seconds. Valid
edits persist. Each timer keeps its original grace.

**Defender Refill Requested** turns on at or below the start volume, even when
the draw stops there. A slight rise cannot cancel the request. A refill can also
start above that threshold. Sustained running confirmed on the current attempt
for a cycle observed at least 15 seconds from the rise clears the alarm and
keeps the request on until completion. After a break the monitor requires 15
fresh seconds of supported running. A corroborated fill already underway at boot
also establishes a request without a start deadline.

If a rising level confirms renewed filling strictly before shutdown, the monitor
clears any earlier deadline or alarm first, even when both readings arrive in
one pass. A premature stop then gets fresh interruption grace at the low return.
The monitor waits until a matching pressure reading arrives or the millisecond
has passed before using a new level to confirm recovery.

An ambiguous stop leaves the outcome unknown and the request on. It starts
neither timer. If the first level proving recovery has the same timestamp as the
shutdown surge, the stop alone preserves any earlier deadline or alarm. A later
supported level at or below the start volume starts normal grace when no
deadline or alarm is pending.

**Defender Refill Overdue** can stay on while the operating state shows a retry
starting. The first confirmed low return after a premature stop arms
interruption grace, including above the start volume. A fault surge alone does
not start that timer. The earliest deadline wins, with interruption taking
precedence on a tie. A completion or sustained recovery at the deadline wins
over expiry. A verified completion clears both flags.

**Defender Refill Reason** shows `awaiting_start` during a normal wait,
`failed_to_start` on its expiry, or `stopped_before_full` for a winning
interruption timer or alarm. The alarm keeps its cause until resolved. `none`
means no pending problem. `unknown` means insufficient evidence. **Defender Time
Until Refill Overdue** counts supported seconds, rounded up. It shows zero while
overdue and no value without a supported deadline. Losing a client does not
pause the countdown. Losing sensor support pauses it and cannot clear an
established request or alarm.

At boot a partial tank above the start threshold can show idle with both flags
unknown. Confirmed idle with two high observations can establish clear
supervision only when there is no outstanding request. This enables
[direct off-state demand and quiet zero](tank-rates.md).

## Recovery and history

**Defender Refill Recovery Status** explains how much the current evidence
supports. A restart forgets the cycle, alarm, cause, timers, and observations.
Calibration and grace settings restore separately.

| Status               | Meaning                                                                               |
| -------------------- | ------------------------------------------------------------------------------------- |
| `live`               | Fresh observations support a clear baseline, a request, a fill, or an alarm.          |
| `restored`           | A compatible past completion was found. Current supervision remains unresolved.       |
| `invalid_record`     | Stored history was rejected. Fresh observations can still establish live supervision. |
| `waiting_for_inputs` | There is no usable history or a previously live monitor has lost support.             |

For example, take a 120 s watch that has run for 45 s. If the client
disconnects, the original deadline still applies. If a sensor loses support, the
monitor withholds the countdown and resumes with 75 s when supported
observations return. An established request stays on. A latched alarm keeps its
cause and zero countdown. If a fill was active without a deadline and returns
off after a gap, a fresh normal watch begins. Only a newly supported premature
stop and low return can establish interruption grace.

An outage that begins during idle after an observed but ambiguous stop preserves
the request without starting a countdown above the start volume. A later draw to
the start volume still starts normal grace.

If a pressure gap breaks a confirmed run, the monitor can recognize ongoing
filling again from the same 20–45 s rise test used after boot. The new interval
must supply its own pressure, level gain, and endpoint observations. A steady
pressure alone cannot restore running, clear an alarm, or prove completion. The
startup count stays unchanged.

If a gap hides the end of a fill recognized without a startup trace, the monitor
waits for a fresh low return and continuous low pressure for two seconds.
Residual pressure such as 7 psi can then establish idle and arm a retry. The
endpoint stays unknown and normal start grace applies. A cold boot at residual
pressure alone cannot establish that a fill took place.

After a power cycle, low water at confirmed idle starts a fresh 120 s watch.
Time without power never counts toward an alarm. A full idle baseline can
establish clear supervision without dating a refill. The monitor needs no clock
or client connection to supervise a new cycle.

### Last successful refill

**Defender Last Successful Refill** dates the latest verified endpoint in UTC.
The optional tank package accepts clock synchronization over the existing Home
Assistant API. An undated completion clears any older timestamp. Synchronization
later in the same boot can date it once from elapsed uptime. A reboot loses that
timing evidence. The stored timestamp has whole-second resolution. ESPHome's
numeric sensor uses a 32-bit float, so current dates shown in Home Assistant can
differ by up to 64 seconds.

The monitor queues only the newest completion after both pressure captures
finish. One 28-byte record holds a format version, tank geometry, the full
settings used for the decision, UTC seconds or an unknown-time marker, and a
checksum. Incompatible calibration, an incomplete record, or an impossible date
prevents restoration. This record cannot establish present water level or clear
an alarm. The ordinary buffered preference write can be lost on a power cut,
leaving the previous timestamp or no history. Idle baselines, requests,
countdowns, retries, and alarms cause no history writes.
