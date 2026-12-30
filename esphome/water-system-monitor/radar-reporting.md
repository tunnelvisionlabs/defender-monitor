# Radar distance reporting

The reader interprets the LD8001H's first ASCII field (`R`) as raw distance and
the second (`F`, or a second `R`) as filtered distance in metres. The radar sets
the stream cadence. The ESP32 drains the UART every 20 ms and checks the
reporting rules once per second. If the stream is silent, the reader can request
Modbus register 1, which supplies only the filtered distance in millimetres. It
accepts distances from 0.15 to 40 m.

The reporting logic compares distances in millimetres and publishes metres.
[Raw distance remains diagnostic only](radar-fallback.md). Tank geometry, volume
calculations, and display unit conversions belong downstream.

## Availability

At a check with new frames, the monitor looks back over the preceding 3 s,
excluding the exact left boundary. It uses the newest 64 frames if the window is
busier than usual. A distance needs all three conditions.

- At least two valid filtered frames have different arrival times.
- At least two thirds of the decoded frames have valid filtered distances.
- The most recent valid distance is at most 1 s old.

This gives a 1 Hz Modbus input room for one miss among three replies. At 10 Hz
the same rule allows ten misses in thirty frames. The age limit prevents a good
early cluster from masking continuing target loss. An isolated valid frame or a
burst at one timestamp cannot establish recovery alone.

At boot and after loss, the first supported check reports the latest valid
reading. Losing confidence clears earlier evidence and unfinished estimates.
With continuing invalid input, the monitor reports loss no later than the first
check more than 1 s after the last valid sample. During silence the monitor
holds without publishing until the first check at least 3 s after the last
frame. A gap of 3 s also starts fresh evidence when a new frame arrives before
that check.

The latest local pressure selects the reporting rule. A failed conversion or a
pressure sample older than 150 ms counts as unknown.

### Comparing availability

The `radar_availability_tests` replay scores seconds 3 to 20 after startup. The
same 10 Hz frames at 2 and 30 psi gave the results below. Each pair compares the
previous latest-field check with the new coverage check, in that order. False
transitions count both edges of a spurious outage or recovery. Loss delay starts
at the first invalid frame or the last frame before silence. Recovery delay
starts at the first frame of stable input.

| Input                             | False transitions | Unavailable (s) | Loss delay (s) | Recovery delay (s) |
| --------------------------------- | ----------------- | --------------- | -------------- | ------------------ |
| One miss at 5.9 or 6.1 s          | 0 / 0             | 0 / 0           | —              | —                  |
| One miss at the 6 s check         | 2 / 0             | 1 / 0           | —              | —                  |
| Invalid from 6 to 7 s inclusive   | 0 / 0             | 2 / 1           | 0 / 1          | 0.9 / 0.9          |
| Invalid from 6 until 14 s         | 0 / 0             | 8 / 9           | 0 / 1          | 0 / 2              |
| Same, one good frame at 10 s      | 2 / 0             | 7 / 9           | 0 / 1          | 0 / 2              |
| Last frame at 6 s, resume at 14 s | 0 / 0             | 5 / 6           | 3 / 3          | 0 / 1              |

The extra unavailable time buys protection against short false recoveries.
Acquisition can also take an extra check at startup. At rates too slow to supply
two distinct arrivals within 3 s, the distance stays unavailable.

## Above 20 psi

The ESP32 starts a new window on entering this mode. At the first check after 3
seconds it publishes the arithmetic mean of **every valid filtered frame**
received since the window opened. At 10 Hz this is about 30 frames. Each frame
counts once, even if its value repeats. A cached observation adds no weight. The
windows do not overlap. The mean retains fractional millimetres and becomes the
next reference. Both rising and falling levels use this rule, including changes
of 10 mm or more.

An isolated invalid frame is skipped, including at a check when the window still
has enough support. A window with no fresh valid frame at its closing check
produces no report. A pressure change to 20 psi or below, or to unknown, cancels
averaging and restores the normal rules at that check. Permeate flushes above 20
psi also use averaging.

For example, 27 frames at 800 mm and 3 at 815 mm give 801.5 mm. The live entity
receives 0.8015 m. Home Assistant may round for display.

## At or below 20 psi, or unknown pressure

The radar looks down from the top of the tank. To calculate the change in water
level, subtract the current distance from the last distance sent to Home
Assistant, including a fractional-millimetre mean.

| Water level              | Radar distance               | When the ESP32 reports                                                     |
| ------------------------ | ---------------------------- | -------------------------------------------------------------------------- |
| Falls by any amount      | Increases                    | Next check                                                                 |
| Rises by 10 mm or more   | Decreases by at least 10 mm  | Next check                                                                 |
| Rises by less than 10 mm | Decreases by less than 10 mm | Require 60 seconds of persistence and send the mean of the final 5 seconds |
| Unchanged                | Unchanged                    | Existing 60-second refresh. Home Assistant can suppress duplicates         |

For example, at 2 psi a change from 739 to 744 mm means the water fell 5 mm. The
ESP32 reports 744 mm at the next check and holds that lower water level if the
distance bounces back to 739 mm. The minute starts with the first small apparent
refill. Readings from 735 to 743 mm can fluctuate within that band without
restarting the timer. A return to 744 mm, a reading outside the band, an invalid
frame, or a gap of at least 3 seconds breaks the run. A reading of 734 mm at a
check qualifies as a 10 mm refill, and a reading of 745 mm qualifies as a
further drawdown.

Once the minute elapses, each filtered frame received within the last 5 seconds
contributes once to the mean. The buffer holds 64 frames, allowing for about 50
at the radar's usual 10 Hz. If pressure rises above 20 psi, the ESP32 clears the
hold and begins a new 3-second window.

## Check the received frame rate

Run the read-only ESPHome action `get_radar_frame_rate` without arguments in
Home Assistant. It returns the last completed interval of about 10 s. Before the
first interval closes, the response has only `duration_ms` of zero. Once ready,
`frames` counts decoded frames, `valid_filtered` counts those with usable
filtered distances, `frames_per_second` uses the measured duration, and `age_ms`
is the time since the interval ended. A disconnected reader can report zero
frames. No periodic Home Assistant entity is added.

The raw-distance diagnostic keeps its independent 60-second refresh. The
protocol diagnostic still updates on transitions. The reader marks stale radar
data unavailable on the first check after 3 seconds without a frame.

## Inspect a paired trace

In Home Assistant **Developer Tools → Actions**, choose the node's read-only
`get_radar_trace` action. Set both integer fields `snapshot` and `page` to zero.
This freezes the latest history without interrupting collection. Save the
response and use its positive `snapshot` number for pages 1 through `pages - 1`.
Repeat any page with the same token. Another request with both fields zero
replaces the snapshot for all clients. Reboot clears both buffers. Restart
retrieval if a request returns `error`.

Concatenate `events` in page order, checking that `first` matches the number
already collected and that the final length equals `total`. Entries use decoder
order. Each row starts with milliseconds from the earliest retained event. The
next field identifies the remaining two values.

| Row type           | Third field                  | Fourth field                                                                 |
| ------------------ | ---------------------------- | ---------------------------------------------------------------------------- |
| ASCII              | Raw distance (m)             | Filtered distance (m)                                                        |
| Modbus             | Always null, unsupported     | Filtered distance (m)                                                        |
| high, low, unknown | Local pressure (psi) or null | Published filtered distance (m), null for loss, or `held` for no publication |

Both ASCII layouts retain independent values, with JSON `null` for an invalid
field. Repeated values and frames drained together are separate measurements and
can share an offset. An unterminated line can finish decoding after a check and
retain its earlier last-byte timestamp. Only preceding rows were available at
that check. High means above 20 psi, low includes 20 psi, and unknown uses the
low-pressure policy. These rows describe local decisions. Home Assistant
delivery and recorded history can differ.

Each page repeats the frozen statistics. `frames` excludes checks. `valid_raw`,
`valid_filtered`, and `valid_pairs` count usable fields and coincidences, and
`raw_absent` counts Modbus frames. `gaps` counts intervals of at least 3 s
between frames. Use frame offsets for shorter interruptions. `span_ms` and
`last_frame_age_ms` measure time from the first event and the last retained
frame to the freeze, respectively. The latter is null without a retained frame.
`age_ms` measures time since freezing.

`max_raw_invalid_ms`, `max_filtered_invalid_ms`, and `max_both_invalid_ms`
measure the longest span from first to last consecutive invalid frame. One
invalid frame spans zero. Runs are clipped at the oldest retained frame, break
at a gap, and never extend into silence. Unsupported raw fields break raw and
joint runs. Check `truncated` for overwritten history.

The rolling and frozen buffers each hold 720 events. At 10 Hz plus one check per
second, a synthetic replay retained 655 frames over 65.5 s. Faster input
shortens that history. Checks continue during silence and can eventually
displace every frame. Retrieve within one 32-bit millisecond clock cycle (about
49 days) to interpret snapshot age.

The ESP32 example's trace object occupies 23,076 bytes, including bookkeeping.
The action returns up to 48 events per page. Host serialization with the build's
ArduinoJson produced a largest page of 1,685 bytes for that replay and 2,184
bytes for a long-value test. This leaves room under ESPHome 2026.11.2's
5,119-byte JSON limit. Temporary heap use and live delivery remain unmeasured.
