# Why raw radar distance stays diagnostic

**Keep automatic substitution disabled.** A steady return from the wrong target
survived every consistency check in the replay below. The monitor uses only
filtered distance for the main entity, including during recovery. A number in
the raw diagnostic does not establish that the water surface is visible.

## Reproduce the comparison

After the [host build](../README.md#build-and-test-without-a-device), run
`.cache/wm-host/radar_fallback_tests` for the per-case scores. The
[fixtures](../../tests/esphome/radar_fallback_inputs.h) use the package's
LD8001H decoder and [reporting gate](radar-reporting.md) with fictional inputs.
They model both ASCII firmware layouts (`R/F` and `R/R`, alternating at 10 Hz)
and 1 Hz Modbus register 1 replies. The reader treats both second ASCII fields
as filtered. Modbus has no raw field. No physical radar firmware version, filter
delay, or failure rate was measured.

Each run lasts 15 s. Quiet water and drawdown use 2 psi, the other cases 30 psi.
The gate checks once per second in either mode. The high-pressure averaging
interval and low-pressure hold affect publications. We score opportunities to
supply a separate estimate only at checks where the filtered entity is
unavailable, regardless of when Home Assistant would record a change.

## Paired fields and lag

For the first seven runs we preserved the original pairs, then hid filtered
readings from 6.0 through 10.9 s in the input to the gate. The generator adds up
to 1 mm of raw jitter and delays filtered distance by 300 ms. The table uses 147
pairs per run before masking. Bias and population standard deviation (SD)
describe raw minus filtered distance. Mean absolute error (MAE) compares the
same frame and then raw from 300 ms earlier. Distances are in mm.

| Input                    |   Bias |      SD |    MAE | Earlier raw MAE | Errors over 10 mm |
| ------------------------ | -----: | ------: | -----: | --------------: | ----------------: |
| Quiet                    |   0.00 |    0.76 |   0.57 |            0.57 |                 0 |
| Draw at 2 mm/s           |   0.59 |    0.89 |   0.82 |            0.57 |                 0 |
| Refill at 1 mm/s         |  −0.29 |    0.88 |   0.69 |            0.57 |                 0 |
| Ripple of ±4 mm          |   0.02 |    2.62 |   2.37 |            0.57 |                 0 |
| Draw reversing to refill |   0.02 |    1.07 |   0.82 |            0.57 |                 0 |
| Real 30 mm step          |   0.61 |    4.26 |   1.17 |            0.57 |                 3 |
| Two 40 m spikes          | 533.34 | 4541.17 | 533.90 |          533.90 |                 2 |

Correcting the known delay helps with ripple and real changes. A large
difference can reflect either a real step or a false return. Quiet water alone
gives no evidence of lag.

## What a fallback would recover

Each masked interval has 50 numeric raw frames in one run spanning 4.9 s.
Filtered-only reporting leaves four checks unavailable in each interval (7
through 10 s). The [experiment](../../tests/esphome/radar_fallback_tests.cpp)
compares two host-only policies at those checks.

- **Direct** accepts the current raw field within the reader's 0.15–40 m range.
- **Guarded** uses the median of five consecutive raw frames on the 100 ms grid.
  It requires a spread of at most 8 mm, adjacent steps of at most 4 mm, and
  agreement within 8 mm of an extrapolation from the endpoints of the preceding
  2 s of uninterrupted filtered data. It expires 3 s after the last valid
  filtered frame. Both candidates yield immediately to returning filtered data
  while the main entity rebuilds confidence.

These are illustrative limits chosen to admit the simulated ripple and bound
exposure. Each cell below gives **accepted checks / MAE / worst error** in mm
against the hidden filtered field. With no substitution the baseline recovers
zero checks and makes zero false estimates. Error is undefined for abstentions.

| Masked case         |           Direct |     Guarded |
| ------------------- | ---------------: | ----------: |
| Quiet               |     4 / 0.25 / 1 |   2 / 0 / 0 |
| Draw                |     4 / 0.75 / 1 |   2 / 0 / 0 |
| Refill              |     4 / 1.25 / 2 | 2 / 0.5 / 1 |
| Ripple              |     4 / 2.75 / 3 |   2 / 2 / 2 |
| Reversal            |     4 / 1.25 / 2 |   2 / 0 / 0 |
| Real step at 7.5 s  |     4 / 0.25 / 1 |   1 / 0 / 0 |
| Spikes at 3 and 8 s | 4 / 9800 / 39200 |   1 / 0 / 0 |

Direct recovered 28 of 28 checks with one error over 10 mm. Guarded recovered 12
of 28 with none, but rejected both the spike and the real draw at 8 s. Lower
error on fewer accepted checks can hide missed changes.

## When the filtered target really disappears in the simulation

The remaining runs have no hidden filtered reference. We score against the
independently specified synthetic trajectory. An estimate counts as false if it
uses a known false return or misses the reference by more than 10 mm.

- **Wrong target.** All 50 raw frames said 805 mm. The surface moved from 800 to
  830 mm at 7.5 s. Direct made four false estimates (MAE 20 mm), guarded two
  (MAE 15 mm), both with a worst error of 25 mm. Only expiry at the 9 s check
  stopped the guarded estimate, 3 s after loss began. Direct continued until
  filtered data returned at 11 s.
- **Isolated and extreme returns.** One plausible frame at 8 s amid 49 joint
  failures fooled direct once, even with zero numeric error. A full run of 50
  returns at the inclusive 40 m limit fooled it four times by 39,200 mm. Guarded
  rejected both at the first eligible check.
- **No source.** Fifty joint failures, fifty missing slots during silence, and
  five filtered-only Modbus failures in separate runs gave neither policy a
  measurement. Silence left two unavailable checks during the gap because the
  stale timer runs from the last frame. The 45 empty slots between Modbus
  replies reflect the slower cadence.
- **Conflict on return.** Fifty accurate raw readings gave direct four and
  guarded two correct estimates. At 11 s raw jumped to 40 m while filtered
  returned at 800 mm. Both candidates stopped immediately. The main entity
  recovered at 13 s on filtered evidence alone.

A future trial would need paired traces with known radar firmware and mode,
independent level observations through real losses, and checks across ripple,
draws, flushes, and recovery. Matching endpoints cannot validate the intervening
path. Any trial should expose estimates separately in metres with an explicit
raw source, age, and expiry. Missing evidence, conflicts, or expiry must make
that estimate unavailable. The measured entity must keep its own loss signal.
