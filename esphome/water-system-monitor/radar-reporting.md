# Radar distance reporting

The reader interprets the LD8001H's first ASCII field (`R`) as raw distance and
the second (`F`, or a second `R`) as filtered distance in metres. The radar sets
the stream cadence. The ESP32 drains the UART every 20 ms and checks the
reporting rules once per second. If the stream is silent, the reader can request
Modbus register 1, which supplies only the filtered distance in millimetres. It
accepts distances from 0.15 to 40 m.

The reporting logic compares distances in millimetres and publishes metres. The
raw diagnostic stays separate. Tank geometry, volume calculations, and display
unit conversions belong downstream.

The first valid reading at boot or after an unavailable state goes out at the
next check. The most recent local pressure sample selects the rule. A failed
conversion or a pressure sample older than 150 ms counts as unknown.

## Above 20 psi

The ESP32 starts a new window on entering this mode. At the first check after 3
seconds it publishes the arithmetic mean of **every valid filtered frame**
received since the window opened. At 10 Hz this is about 30 frames. Each frame
counts once, even if its value repeats. A cached observation adds no weight. The
windows do not overlap. The mean retains fractional millimetres and becomes the
next reference. Both rising and falling levels use this rule, including changes
of 10 mm or more.

An isolated invalid frame is skipped. An invalid reading at the check or a stale
gap discards the unfinished window. A window with no fresh frame at its closing
check produces no report. A pressure change to 20 psi or below, or to unknown,
cancels averaging and restores the normal rules at that check. Permeate flushes
above 20 psi also use averaging.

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
