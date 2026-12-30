# Pressure startup and shutdown capture

The pressure input is at the Defender pump inlet. Both a production cycle and a
permeate flush can pressurize it. A capture marks a pressure rise. The trace
alone cannot confirm motor engagement, a fault code, or production. A failed
attempt that never reaches 5 psi will not trigger a capture.

## Trigger and reporting

- The ADC takes a single conversion every 50 ms (20 Hz target). The ADS1115
  conversion setting is 860 samples/s. The Myron input keeps its 1 s poll.
- **Normal start.** The detector arms after at least 2 continuous seconds at or
  below 3 psi. The first reading at or above 5 psi starts a 15 s capture. This
  allows for residual pressure without changing the pressure reading or its zero
  latch.
- **Retry with residual pressure.** If a capture reached at least 20 psi, start
  watching for a retry when it ends. At least 2 continuous seconds at or below
  15 psi arm a new capture on the next reading at or above 20 psi. For example,
  a steady 7 psi can arm this rule. The normal rule stays active and can start
  the capture earlier at 5 psi if the line settles to 3 psi or below for 2 s.
  With tank supervision, a
  [fill recognized after boot](refill.md#power-restored-during-a-fill) can also
  enable the residual rule. Its observed return to idle starts the dwell.
  Neither the missed start nor a flush rebound adds a startup count.
- The controller backs off progressively. There is no retry timeout or scheduled
  burst. Each qualifying recovery opens a fresh capture, and pressure staying
  low produces no further bursts. A latched pressure fault needs independent
  confirmation from the controller.
- Readings between the arming and rise thresholds keep a rule armed. An invalid
  reading or a gap over 150 ms disarms both rules while waiting. Fresh low
  readings are required before either rule can fire again.
- A capture continues through pressure loss. Further rises within the 15 s
  window belong to the same trace. Both low timers start fresh after each
  capture. Only the normal rule is available at boot.
- During capture, the existing Pressure entity publishes once per 100 ms slot
  with a valid sample. Zero, fault, and recovery transitions can publish
  immediately. Afterward the usual 1 psi change or 60 s refresh applies, with
  normal updates limited to 1 Hz. API batching is 20 ms across this node. Home
  Assistant history can omit repeated readings.
- Pressure Startup Count Since Boot increments on the rise. Pressure Startup
  Capture goes from Waiting to Recording and then Complete or Incomplete. The
  Last Pressure Startup entities retain the preceding result while Recording and
  update together at the end.

## Local startup interpretation

The sampler evaluates each conversion, including readings between live reports.
These provisional signatures use elapsed time from the observed rise. The 15 s
recording continues independently of the decision.

- Before 4 s, reaching 30 psi and then falling to 15 psi or less suggests an
  early collapse. Both the estimated and decision times use the low reading.
- From 4 through 6 s, a drop of at least 10 psi from at least 30 psi to at most
  28 psi in 600 ms suggests engagement. The endpoint dates engagement. The
  baseline can precede 4 s. Even a deep dip here can be normal.
- After engagement, from 6 through 8 s, look for a 5 psi rise within 250 ms. Two
  consecutive readings of at least 50 psi, at most 350 ms apart, must confirm it
  within 1 s of the rise and by 8 s. The first may be the rise itself. Estimate
  shutdown at the closest qualifying pre-rise sample and record the second high
  as confirmation. Returning to or below the pre-rise pressure before
  confirmation lets a separate rise qualify. A continuing surge keeps the first
  step's onset and one-second deadline, even if pressure rises in stages.
- For sustained running, require engagement and a full second from 8 s onward at
  or above the startup minimum and at least 5 psi above the dip, with at most 3
  psi between extremes. This provisional stability check rejects isolated
  spikes. The first stable reading dates recovery, and the end of that second
  confirms it.

Invalid conversions and gaps over 150 ms interrupt pending evidence, except for
the explicit 350 ms allowance between consecutive confirming highs. Recognition
can resume on fresh evidence. Without a supported result by the end of capture,
the outcome is uncertain. A decision already reached survives later data loss,
even when the recording is Incomplete.

Under **Configuration**, change Startup Minimum Pressure (30), Startup Collapse
Pressure (15), Pump Engagement Pressure Drop (10), Pump Engagement Maximum
Pressure (28), and Startup Fault Surge Pressure (50). Values use 0.5 psi steps
from 0 through 100 psi. The drop must be positive and collapse must be below the
minimum. Invalid edits retain the previous values. Accepted edits show
immediately and take effect at the next capture, including retries. ESPHome
restores saved values locally on boot, using defaults for absent or invalid
settings. Allow the ESPHome preferences write interval before power loss. Start
and retry arming use their fixed limits above.

## Reading the result

Times are seconds from the observed rise. Each time window includes its start
and excludes its end. Means use the samples in that window.

| Diagnostic                        | Measurement                                                                       |
| --------------------------------- | --------------------------------------------------------------------------------- |
| Mean Before Rise                  | Mean over the preceding 2 s, including any initial ramp                           |
| Peak                              | Highest pressure from 0 to 15 s                                                   |
| Mean 3 to 5 s                     | Reference pressure before the nominal 5 s mark                                    |
| Minimum 5 to 15 s                 | Lowest pressure in the following 10 s, including a valid zero                     |
| Time to Minimum 5 to 15 s         | Seconds from the rise to the first occurrence of that minimum                     |
| Drop From 3 to 5 s Mean           | Reference minus minimum in psi. Negative means the minimum exceeded the reference |
| Mean 13 to 15 s                   | Mean of the final 2 s                                                             |
| Valid Samples and Invalid Samples | Counts of recorded attempts from 0 to 15 s, excluding the lead-in                 |
| Max Sample Gap                    | Longest gap between valid samples, including the gap to the end, in ms            |

Complete describes data coverage. At least 270 of the nominal 300 samples must
be present, with no invalid samples, overflow, or gap over 150 ms. The lead-in
and both reference and late windows must contain data. Incomplete clears the
pressure and timing estimates to unknown. Counts, the gap, and the recorded
trace remain available. Skipped polls show up in the timestamps and coverage,
separately from failed conversions.

## Shutdown capture

After sustained running, the first rise of at least 10 psi to at least 55 psi
within 1 s triggers a separate recording. One second spans 20 nominal polls,
allowing a ramp across multiple conversions while excluding gradual drift. Only
continuous running samples qualify. Invalid readings or gaps over 150 ms break
the comparison. The starting pressure may already exceed 55 psi. Only one
shutdown can trigger per startup attempt, even on a larger rebound. These
provisional limits need checking against local transients.

Under **Configuration**, Shutdown Pressure Threshold (55 psi, range 30–90) and
Shutdown Pressure Rise (10 psi, range 0.5–100) follow the same half-psi steps,
validation, restoration, and next-attempt rule as the startup settings.

The trigger sets offset zero and starts 100 ms live slots on Pressure. If
startup capture is still active, it keeps recording under its original number
and clock. Only one live schedule runs. Immediate validity and zero reports
continue, and ordinary reporting resumes after both recordings finish.

The shutdown buffer aims for 2 s before the trigger and includes the first
sample at or after +20 s. Complete requires at least 397 of the nominal 441
points, no overflow or invalid samples, and gaps of at most 150 ms including the
lead-in boundary. The 480 trace slots and 49 history slots use 4,232 bytes of
fixed sample storage on ESP32, plus bookkeeping. The optional tank package uses
an additional 392 bytes for shutdown detection after a missed start. Building a
JSON response uses additional temporary memory. A newer shutdown replaces the
buffer, and reboot clears it. Recording quality alone cannot identify a flush.

## Interpreting the shutdown

The first qualifying shutdown report starts the pause. All subsequent delays use
that report as zero, even if pressure peaks later.

- A likely flush needs a trough at or below 32 psi, then a rise of at least 10
  psi from the trough to at least 35 psi. A **later** reading must reach 45 psi
  within 5 s of the rise and within 20 s of shutdown. Both limits are inclusive.
  For example, after 25 psi, a 38 psi report at +10 s followed by 53 psi at +11
  s gives a 10 s delay and an 11 s confirmation offset. No fixed pause length
  establishes a flush.
- The first reading at or below 15 psi before confirmation indicates direct
  decay and leaves the delay unknown. After confirmation it marks the end of
  repressurization and preserves the measured delay.
- A plateau, a missing trough, or an unconfirmed spike leaves the sequence
  uncertain at 20 s. A failed conversion or a gap over 150 ms during the pause
  also leaves it uncertain. A rebound during the pause consumes a pending start
  trigger without counting another attempt. A fresh low dwell and rise can still
  start a later attempt.

Under **Configuration**, Flush Minimum Dip Pressure (32 psi) sets the highest
qualifying trough. Flush Rebound Pressure (35 psi) and Flush Confirmation
Pressure (45 psi) set the two endpoints. Idle Pressure Threshold (15 psi) must
be below the dip limit. All accept 0–100 psi in half-psi steps, restore on boot,
and apply on the next attempt. The 10 psi rebound rise stays fixed independently
of Shutdown Pressure Rise. Idle applies only to the shutdown sequence. It leaves
early collapse and retry arming limits unchanged.

These rules have synthetic trace coverage. Compare local shutdown traces with
the candidate limits before relying on the interpretation. Inlet pressure alone
cannot determine tank level or why a refill stopped.

## Home Assistant diagnostics

**Pressure Phase** describes the current inference. A startup failure can remain
in the results after the phase returns to idle. Pressure evidence cannot
establish a panel fault code, motor state, or production.

An invalid conversion or a gap over 150 ms leaves the live phase Unknown until a
fresh low dwell or a supported transition. The historical results remain
available. A Home Assistant disconnect alone does not interrupt sampling or
reset the phase clock.

| Phase          | Evidence                                                                                  |
| -------------- | ----------------------------------------------------------------------------------------- |
| Unknown        | Boot without a low dwell, an invalid reading, or unresolved evidence                      |
| Idle           | A low dwell armed a start rule, or pressure reached idle during shutdown or after a flush |
| Starting       | The start or retry rule detected a fresh rise                                             |
| Engaged        | The timed pressure drop suggests engagement                                               |
| Running        | Recovery met the stability test                                                           |
| Failed startup | An early collapse or confirmed fault surge                                                |
| Shutdown pause | The first qualifying shutdown step after running                                          |
| Repressurizing | The rebound has a separate confirming reading                                             |

Group **Pressure Boot ID** (a random eight-digit hexadecimal marker generated at
boot) with **Pressure Startup Count Since Boot**. Zero means no attempt. Each
rise increments the count and clears the current attempt's offsets. **Pressure
Startup Result** reports Waiting, In progress, Early collapse, Fault surge,
Running, or Uncertain. **Last Pressure Startup Number** and **Last Pressure
Startup Result** identify the attempt behind the existing summary measurements.
They advance together when the 15 s recording ends, including on Incomplete.
Before the first summary the number is unknown. **Pressure Startup Capture**
still describes recording coverage.

**Pressure Shutdown Result** is None before a qualifying shutdown, Pending
during the pause, Direct decay if idle came first, Rebound during confirmed
repressurization, Finished after its return to idle, or Uncertain when the
evidence did not resolve the path.

| Entity                                | Time origin or measurement                                                              | Snapshot key              |
| ------------------------------------- | --------------------------------------------------------------------------------------- | ------------------------- |
| Pressure Phase Since Boot             | Uptime when the current phase became known, in seconds                                  | `phase_since_ms`          |
| Pressure Engagement Offset            | Seconds from startup to the engagement dip                                              | `engagement_ms`           |
| Pressure Startup Outcome Onset        | Seconds from startup to the collapse, estimated fault stop, or start of stable recovery | `onset_ms`                |
| Pressure Startup Outcome Confirmation | Seconds from startup to the supported decision                                          | `confirmed_ms`            |
| Pressure Shutdown Offset              | Seconds from startup to the shutdown trigger, or estimated stop for a fault surge       | `shutdown_ms`             |
| Pressure Shutdown to Rebound Delay    | Seconds from shutdown to the first supported rebound                                    | `rebound_delay_ms`        |
| Pressure Rebound Confirmation         | Seconds from shutdown to the confirming reading                                         | `rebound_confirmation_ms` |
| Pressure Rebound                      | Pressure at the first supported rebound, in psi                                         | `rebound_psi`             |

The phase clock starts when the evidence supports the transition. For example,
the age of Repressurizing starts at confirmation, while the delay dates the
earlier rise. Absent timings and pressures are unknown, including the delay when
a flush was skipped.

### Check recovery after a disconnect

1. Note the boot ID, count, phase, and phase start. With the monitor still
   powered, disconnect the Home Assistant client during an observed cycle.
   Sampling and recognition continue locally.
2. Reconnect and let the native API refresh its cached entities. Separate
   entities can arrive at different times. For one consistent view, run
   **Developer Tools → Actions** → ESPHome → `get_pressure_diagnostics` without
   arguments. The response includes `boot_id`, `attempt`, `capture`,
   `summary_attempt` (zero before the first summary), `summary_result`, `phase`,
   `startup_result`, `shutdown_result`, and the fields above. Missing readings
   are JSON `null`. All `_ms` values use milliseconds.
3. Check that the same boot and attempt retain their offsets. A changed boot ID
   starts a new history. On a retry, associate the old summary with
   `summary_attempt`. Read `phase_age_ms` directly or subtract `phase_since_ms`
   from `uptime_ms`. Repeating the action during a steady phase should increase
   age while preserving the start time. A read does not cause a transition or
   replay missed events.

## Retrieve the latest traces

After installing the firmware, open **Developer Tools → Actions** in Home
Assistant. Under ESPHome, run a read-only action without arguments on a client
supporting
[ESPHome action responses](https://esphome.io/components/api/#action-responses).

- `get_pressure_startup` returns the latest capture, including its status while
  recording.
- `get_previous_pressure_startup` returns the preceding capture, including while
  the latest one is recording. It returns Waiting and number zero until a second
  capture begins.
- `get_pressure_shutdown` returns the latest shutdown capture with the number of
  the associated startup. It may refer to an earlier attempt.

Waiting and Recording return only the capture number and status. Once finished,
the response also contains two aligned arrays, `offset_ms` and `psi`. Check that
both lengths match `count` before using the data. Negative offsets cover the 2 s
lead-in. Missing pressure is JSON `null`. Use the measured offsets for analysis,
since delivery time can vary.

The two startup buffers rotate at the start of each attempt. Save responses by
capture number to compare more than two attempts during progressive backoff. The
oldest startup trace is overwritten on the next start, and both are lost on
reboot. No action replays data to the live pressure entity.
