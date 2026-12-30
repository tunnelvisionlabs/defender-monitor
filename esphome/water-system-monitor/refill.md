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
first supported shutdown trigger or direct return to idle, the monitor freezes
`completed`, `interrupted`, or `unknown`. A later peak or withdrawal during
flushing cannot revise the decision. A confirmed rebound starts flushing, direct
decay skips it, and an unresolved plateau leaves the state unknown. Invalid
pressure hides the current state but retains a decided outcome. Losing level
support alone preserves witnessed pressure progress.

Set **Defender Full Volume** to the normal stop volume in US gallons (0–10,000,
initially 0 for unset). **Defender Full Tolerance** allows a shortfall of 0–100
gal, initially 3. Both use 0.1 gal steps. Valid edits persist locally and apply
to the next attempt. Full must exceed tolerance.

With full set to 100 and tolerance to 3, two reports at or above 97 gal at least
6 s apart establish completion. This avoids counting adjacent reports that share
a radar averaging block. Otherwise, a latest reading below 97 with another low
at least 6 s earlier indicates interruption. A lone final high leaves the result
unknown. The monitor uses the newest report per elapsed second since engagement
over the last 90 s, requires a report within 6 s of shutdown, and discards
earlier evidence on level loss or recalibration.

## Power restored during a fill

Before the first idle baseline or witnessed start, sustained pressure above 20
psi and a corroborated gain of at least 0.30 gal over 20–45 s can establish a
running refill. A real intermediate level must support the rise. A single jump,
a falling tank during a flush, or a cached reading cannot qualify. Pressure gaps
over 150 ms, invalid input, and setting changes restart the candidate. Once
recognized, the same shutdown and rebound checks apply, and a direct low return
can end the fill. A gap cannot establish a stop.

This path creates no startup count, capture, or engagement time. Pressure Phase
can remain unknown while the combined state shows running. Demand still requires
witnessed production evidence. Two fresh high readings at least 6 s apart during
confirmed idle can establish a full baseline without attributing a completion to
a past cycle.
