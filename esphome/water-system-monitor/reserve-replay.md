# Standalone reserve replay

The [reserve forecasts](reserve.md) run on the water monitor. These host
examples use simulated observations, the production monitor code, and a
subscriber that reads the current ESPHome entity states on reconnect. No
recorder, dashboard, or client settings supply inputs.

After the
[example and host builds](../README.md#build-and-test-without-a-device), run the
following command to repeat the checks and print the measurements.

```powershell
ctest --test-dir .cache/wm-host -V -R 'water_monitor[.]forecast_(node|gap|latency|burst)$'
```

## Reading the two answers

The fictional tank has 1,500 mm empty distance and 2.794 US gal/in. The start
and full settings are 40 and 100 gal with 3 gal tolerance. The ordinary and
interruption grace periods are 120 and 20 s. The forecast assumes a 15 s pending
delay, 3 gal/min production, and 0.30 gal/min each for uncertainty and balance.
Calibrate these values separately for each installation.

The [node replay](../../tests/esphome/forecast_node_tests.cpp) establishes high
idle first. It converts gallons to filtered metres with
`(1500 − gallons / 0.11) / 1000`. The nearest float for 40 gal is just above the
threshold in gallons. The adjacent float on the low side starts the request. The
replay checks both, with no rounding of the start decision. Durations below
match the published values within 0.01 minute.

| Evidence                                  | Expected operation     | Without refill   |
| ----------------------------------------- | ---------------------- | ---------------- |
| Idle, 60 gal losing 5 gal/min             | 24 min                 | 12 min           |
| Pending at 40 gal losing 5 gal/min        | 19.625 min             | 8 min            |
| Retry at 60 gal carrying a 4 gal/min draw | 15 min                 | Demand uncertain |
| Running, 60 gal losing 2 gal/min          | 30 min                 | 12 min           |
| Running, 60 gal gaining 1 gal/min         | No projected depletion | 30 min           |
| Overdue, off, 60 gal losing 5 gal/min     | 12 min                 | 12 min           |
| Confirmed flush, 96 gal losing 3 gal/min  | 32 min                 | Demand uncertain |

Quiet idle leaves both durations blank. Pressure loss clears both forecasts
while a measured draw can remain available. Verified empty gives two zeros even
without pressure. In a second run, a client misses a failure, retry, and later
change to filling. Reading the four states in a different order on reconnect
gives the same answers as continuous observation at that instant.

The [radar gap replay](../../tests/esphome/forecast_gap_tests.cpp) loses
filtered support for 16, 18, and 33 s, both at idle and across startup. A
plausible raw distance and an isolated filtered frame cannot restore the
estimate. The first supported level starts a new interval. A repeated level
alone cannot renew an ageing rate.

## How long changes take to appear

The [latency replay](../../tests/esphome/forecast_latency_tests.cpp) first
isolates the estimator. It samples a running tank once per second from −150
through +70 s, with 78 gal at the change and levels quantized to 0.11 gal, ties
to even. For both 1 to 4 and 4 to 1 gal/min net loss, every second from +40
through +70 had both durations within 15% of the true values and demand within
0.15 gal/min. The first 15 consecutive acceptable readings began at +25 and +37
s respectively.

The separate 10 Hz radar replay passes ASCII frames through the reader, the
[reporting filter](radar-reporting.md), and tank calibration. At 38 psi it uses
trimmed three-second blocks and the 2:1 blend. At 2 psi it holds a 2 mm apparent
refill for 60 s, then reports drawdown at the first check. Each duration uses
its own 15 consecutive seconds within 15% of the reference. The two time columns
give the start of that interval relative to the true change and to the first
changed level report. Peak absolute percentage error and missing time cover +1
through +120 s. SD is the population standard deviation of signed percentage
error from +40 through +70 s.

| Net loss (gal/min)   | Forecast       | From change | From report | Missing | Peak error |    SD |
| -------------------- | -------------- | ----------: | ----------: | ------: | ---------: | ----: |
| 1 to 4               | Primary        |        33 s |        30 s |     0 s |    300.81% | 0.34% |
| 1 to 4               | Without refill |        30 s |        27 s |     0 s |     75.37% | 0.21% |
| 4 to 1               | Primary        |        36 s |        33 s |     0 s |     74.95% | 1.46% |
| 4 to 1               | Without refill |        30 s |        27 s |     0 s |     42.73% | 0.38% |
| Idle correction to 5 | Primary        |        20 s |        19 s |    19 s |      4.47% | 1.34% |
| Idle correction to 5 | Without refill |        20 s |        19 s |     6 s |  9,943.19% | 0.65% |

**A short period of severe overestimation occurred after the idle correction.**
At +7 s the extended fit still covered 157 s and reported only 0.0498 gal/min.
The no-refill duration reached 1,555.02 min against 15.48 min at the new draw.
It was outside the band for 13 s. An actual slow draw can also give a long
duration, so the monitor retains the measured estimate.

With household use stopping during a refill, net loss changed from +1 to −3
gal/min with a 2 mm sinusoidal ripple of period 4.7 s. Both expected answers
were blank. The primary still gave finite minutes for 20 s and the no-refill
forecast for 26 s in total. The first 15 appropriate blank readings began at +21
and +33 s, or 18 and 30 s after the first changed report. The running demand
residual had a standard deviation of 0.064 gal/min over +40 through +70 s. All
replay cases settled within the observation period.

## Pressure and build evidence

The [burst replay](../../tests/esphome/forecast_burst_tests.cpp) compares
pressure alone with forecast calculations and publication on the same
timestamped samples. The clean startup had 300 valid conversions and a 50 ms
maximum gap. Injecting one skipped and one invalid conversion gave 298 valid
conversions and a 100 ms maximum gap in both runs. Stored sample order and
decisions matched through shutdown. Engagement, running onset, confirmation, and
shutdown occurred at 5, 8, 9, and 30 s from the rise. The rebound began 10 s
after shutdown and was confirmed at 11 s.

The fictional ESPHome 2026.11.2 build with ESP-IDF 5.5.5 and both optional
packages produced a 959,344-byte application image with 875,664 bytes free in
the app partition. The linker reported 95,572 of 180,736 RAM bytes used, leaving
85,164 bytes in that budget. These figures do not measure free heap or stack at
runtime. Actual conversion jitter under load, radio delivery, Home Assistant
rendering, and installation accuracy still require physical checks.
