# Pressure-fault recognition

`monitor_recognition` interprets acquired native RGB565 frames on the ESP32,
independently of MQTT and rendering. It recognizes only `pressure_fault` and
`off`. Other modes, numeric TDS, fault subtypes, and independent LED states
remain unknown. The
[controller manual, pages 54–55](https://usws-pdfs.s3.us-east-2.amazonaws.com/media/pdf/USWaterDefenderROSystemManual.pdf)
documents OFF and PF. Generic PF does not depend on distinguishing flashing,
steady, or unlit status-LED phases.

## Calibration and interpretation

The camera owner obtains the validated active profile for each matching boot,
camera-control generation, and fresh frame. Pending camera/profile changes,
settling, absent calibration, or mismatched context cannot produce a reading.
The profile's geometry remains an owner assertion; recognition cannot detect
physical movement independently.

Every nonblank character requires **all seven calibrated segment positions**. An
alignment profile containing only bars observed in OFF remains valid for
alignment but is insufficient for recognition. Unknown geometry never means
unlit: otherwise an O could be mistaken for 8 or an F for E. Complete and verify
the missing outlines in the [calibration editor](calibration-editor.md).
`pf_calibrated` reports geometric readiness for at least one supported PF
placement, not physical PF accuracy.

The decoder checks `a,b,c,d,e,f,g` illumination against exact O, F, and P masks.
PF supports either leading or trailing blank padding; actual PF padding/font
still requires panel evidence. It does not concatenate partial characters across
frames. A generic PF is current immediately when a complete code is
identifiable; missing TDS or subtype evidence does not delay it.

Pixels count as red when R is at least 64 and exceeds both G and B by at least
32, on expanded 8-bit RGB565 channels. Samples come from the central half of
each quadrilateral in both dimensions, with at least four source pixels; its
full outline remains the halo/background reference. This avoids testing the tips
beside a neighboring lit bar. A calibrated bar is on with at least 35% red
samples, off with at most 5%, and uncertain between them. Unexplained bright red
pixels (R at least 96) outside a three-pixel guard around known outlines veto a
character above 8% of its bright pixels, allowing at most two isolated pixels. A
blank position permits at most two bright pixels. These are configured optical
thresholds, not measured accuracy or confidence probabilities. Glare, clipping,
alignment, and exposure must be checked on actual images.

OFF requires at least three consecutive matching acquisitions spanning 500 ms,
with no gap above one second. PF entry bypasses this recovery delay. Blank,
partial, ambiguous, or failed input resets confirmation. Continued fresh OFF
renews from new acquisitions even when the pixels remain unchanged. A controller
state beyond OFF cannot establish recovery until its recognizer is implemented.

## Observation contract

`monitor_recognition.h` declares owned snapshots with no retained image pointer.
The current state is `unknown` unless validity is `fresh`. Invalid or incomplete
calibration, unreadable evidence, unavailable acquisition, invalid/repeated
source identity, confirmation, and staleness have separate validity values. An
observation expires one second after its **source acquisition**, including when
the producer stops and only readers continue. Queries do not renew it.

The boot session, acquisition sequence, source time, source age, camera
revision, and calibration revision identify the evidence. Times are monotonic
microseconds since that boot. `window_start_us` is an actual qualifying
acquisition: initial OFF confirmation spans 500 ms to at most 1.5 seconds;
continued OFF uses the previous qualifying source, and PF uses the current
source alone. Only counters and timestamps are retained, with no sequence image
history.

`confirmed_off`, `confirmed_pf`, and `degraded` count producer outcomes within
the boot. A physical trial compares these counters so an unreadable frame or
wrong-state result between inspection samples cannot be hidden by later
recovery.

`last_confirmed` is explicitly historical, with its original state, source,
window, revisions, and increasing age. Uncertainty does not turn that history
into a freshly confirmed fault or imply recovery. A new boot clears it. Future
display/reporting consumers must preserve this distinction and account for
elapsed time after receiving a snapshot.

The explicit read-only inspection operation 20 returns JSON protocol 1 through
USB or paired HTTPS. INFO advertises the protocol without enlarging its normal
payload with the full observation. For example, using fictional routing:

```powershell
python tools/monitor_usb.py --address 192.0.2.10 --trust-file local/owner.json --profile xiao-esp32s3-sense-ov3660-round-display --bundle artifacts/candidate observation
```

The client verifies the selected target/build, boot, validity, provenance,
masks, and current-versus-historical state. `age_us` is evaluated on the device;
`request_elapsed_us` bounds additional client-request time. This diagnostic
command does not publish MQTT or drive Home Assistant.

## Resources and validation

Initialization allocates one 76,800-byte PSRAM classification map. Geometry is
rasterized only when its session/revision changes. Each acquired frame scans at
most 76,800 pixels; no allocation, retained source, queue, task, flash, or
network I/O occurs in the recognition path. Allocation failure leaves
recognition explicitly unavailable while capture, preview, and service continue.
The configured processing budget is 100 ms per call, including geometry
preparation; the sampled free-internal-memory target is at least 16,384 bytes.
These targets are separate from hardware measurements and the eventual HA
latency assessment.

Native regression scenarios exercise production recognition with independently
labeled fictional RGB565 scenes: PF entry and persistence, both controlled
padding arrangements, LED dark phases, partial-code transitions, positive OFF
recovery, uncertainty, stale/cached/future input, changed calibration/session,
unknown geometry, extra strokes, glare, resource failure, and bounded ownership.
They establish covered behavior, **not physical PF accuracy**.

For an explicitly selected, independently labeled stable panel, run the opt-in
read-only `tests/hardware/panel_recognition.py` trial. It records a 60-second
sequence, exact build, new acquisitions, current OFF/PF, processing/memory
samples, adjacent diagnostic images, and unchanged saved calibration under a new
ignored evidence directory. Private captures are never CI prerequisites. Real PF
and fault-to-recovery optical trials remain unverified when the owner cannot
produce those states; OFF evidence does not establish them. Final shroud, refit,
other panel modes, and combined MQTT workload are separate acceptance.
