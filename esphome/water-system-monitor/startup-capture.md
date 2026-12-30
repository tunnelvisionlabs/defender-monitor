# Pressure startup capture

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
- The controller backs off progressively. There is no retry timeout or scheduled
  burst. Each qualifying recovery opens a fresh capture, and pressure staying
  low produces no further bursts. A latched pressure fault needs independent
  confirmation from the controller.
- Readings between the arming and rise thresholds keep a rule armed. An invalid
  reading or a gap over 150 ms disarms both rules while waiting. Fresh low
  readings are required before either rule can fire again.
- A capture continues through pressure loss. Further rises within the 15 s
  window belong to the same trace. Both low timers start fresh after each
  capture. Only the normal rule is available after boot.
- During capture, the existing Pressure entity publishes once per 100 ms slot
  with a valid sample. Zero, fault, and recovery transitions can publish
  immediately. Afterward the usual 1 psi change or 60 s refresh applies, with
  normal updates limited to 1 Hz. API batching is 20 ms across this node. Home
  Assistant history can omit repeated readings.
- Pressure Startup Count Since Boot increments on the rise. Pressure Startup
  Capture goes from Waiting to Recording and then Complete or Incomplete. The
  Last Pressure Startup entities retain the preceding result while Recording and
  update together at the end.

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

## Retrieve the two latest traces

After installing the firmware, open **Developer Tools → Actions** in Home
Assistant. Under ESPHome, run either read-only action without arguments on a
client supporting
[ESPHome action responses](https://esphome.io/components/api/#action-responses).

- `get_pressure_startup` returns the latest capture, including its status while
  recording.
- `get_previous_pressure_startup` returns the preceding capture, including while
  the latest one is recording. It returns Waiting and number zero until a second
  capture begins.

Waiting and Recording return only the capture number and status. Once finished,
the response also contains two aligned arrays, `offset_ms` and `psi`. Check that
both lengths match `count` before using the data. Negative offsets cover the 2 s
lead-in. Missing pressure is JSON `null`. Use the measured offsets for analysis,
since delivery time can vary.

The two buffers rotate at the start of each capture. Save responses by capture
number to compare more than two attempts during progressive backoff. The oldest
trace is overwritten on the next start, and both are lost on reboot. Neither
action replays data to the live pressure entity.
