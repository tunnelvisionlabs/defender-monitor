# Camera and panel calibration

The calibration tool adjusts the monitor's camera, applies measured panel
regions, selects local alignment views, and explicitly saves a profile for
independent operation. It uses paired HTTPS from elsewhere on the local network
or the trusted USB service connection. MQTT and Home Assistant are not required.
Remote camera adjustment, profile application, segment alignment, durable
readback, and cold-start reload have been exercised on the supplied assembly.
The [browser editor](calibration-editor.md) adds visual draft editing,
snapshots, and explicit camera/Apply/Save controls using the same API. The
file/command client remains available for scripted or USB service work.

Profiles made before the final shroud and geometry settle are provisional.
Changes to the mount, tray angle, stock camera pose, sensor, or panel require a
framing/calibration review.

## Owner workflow

First install the trusted candidate at the desk and retain the existing Wi-Fi
settings and owner pairing. See [installation](firmware-installation.md) and
[setup](device-setup.md). Use Python 3.12 with the bundle's pinned requirements.
The bundle includes `calibrate_monitor.py`; in a checkout it is under `tools/`.
Select the actual route, owner file, hardware profile, and trusted bundle. The
address below is fictional:

```powershell
$hardwareProfile = "xiao-esp32s3-sense-ov3660-round-display"
$connection = @("--address", "192.0.2.10", "--trust-file", "local/owner.json",
  "--profile", $hardwareProfile, "--bundle", "artifacts/candidate")
python tools/calibrate_monitor.py @connection status
python tools/monitor_usb.py @connection image --output local/captures/before.png
```

Status reports the current boot/revision, camera controls, exposure-code limit,
image controls, selected profile, saved revision, and errors. Automatic-mode
exposure/gain values are cached driver codes, not live measurements.

Tune in the actual dark/shrouded scene. Explicit manual exposure/gain values
disable their corresponding automatic loops. These example values are starting
inputs, not accepted settings for a particular panel; use the reported bounds
and inspect new images after changes:

```powershell
python tools/calibrate_monitor.py @connection camera --exposure-code 50 --gain-code 1
python tools/monitor_usb.py @connection image --output local/captures/tuned.png
```

Exposure is an integer OV3660 driver code from zero to the probed vertical
timing limit, **not microseconds**. Gain is a driver code from zero through 64,
not dB or a measured multiplier. `--auto-exposure`, `--auto-gain`, and
`--auto-white-balance` each accept `on` or `off`. A manual value together with
an explicitly enabled corresponding loop is rejected. Check separated character
strokes, LED visibility/color, glare, and missing strokes/bands over time;
manual exposure alone does not prove focus or remove every optical halo.

Create a private template from actual camera context, then fill its geometry
identifier and measured regions from current native images:

```powershell
python tools/calibrate_monitor.py @connection template --output local/calibration/panel.json
python tools/calibrate_monitor.py @connection apply --file local/calibration/panel.json
python tools/calibrate_monitor.py @connection align --reference digit1
```

The template deliberately has `null` regions and cannot be applied unchanged.
Successful application is temporary until explicitly saved. The client waits for
compatible post-settling pixels before reporting the profile applied.

Alignment shows a contextual crop and yellow outlines on the Round Display. For
a digit with marked segment geometry, it outlines each known segment's
quadrilateral, following the actual slanted bars. Otherwise, it uses the digit
or LED rectangle. Use it to verify fit or guide optional physical reseating.
Precise mechanical adjustments proved difficult on the installed carrier; with
the camera stably framed, correct regions and corners from the computer instead.
References are `digit1`, `digit2`, `digit3`, `status_led`, and
`water_quality_led`; select a second separated visible reference to check
rotation as well as translation. The outline comes from the selected profile;
selecting a view does not alter its regions or certify alignment. Stale/error
images are blanked normally.

```powershell
python tools/calibrate_monitor.py @connection align --reference water_quality_led
python tools/calibrate_monitor.py @connection align --reference off
python tools/calibrate_monitor.py @connection save
python tools/calibrate_monitor.py @connection saved
python tools/calibrate_monitor.py @connection export --saved --output local/calibration/accepted.json
```

Saving requires an active compatible profile and confirms the durable revision
through commit/readback. A compatible saved profile reloads at cold start,
including camera controls, without a computer. Missing/corrupt/incompatible data
is explicit. `active`/`PROFILE APPLIED` means the profile and settings were
validated and a matching new source was acquired; physical geometry remains an
owner assertion. It is not a recognized RO reading or automatic alignment score.
Manual camera tuning invalidates active calibration/alignment while preserving
the previous saved record; apply a matching complete profile before saving.

For a computer-only correction, capture a fresh image and export a new draft
file. Edit its regions or segment corners in native coordinates, apply it,
inspect the result, and explicitly save the accepted revision. Keep the mount
fixed throughout. These commands do not require a firmware installation:

```powershell
python tools/calibrate_monitor.py @connection export --output local/calibration/draft.json
python tools/calibrate_monitor.py @connection apply --file local/calibration/draft.json
python tools/calibrate_monitor.py @connection save
```

For USB service, replace the address/trust arguments with an explicitly selected
`--port PORT`, retaining profile/build selection. No command scans for devices,
automatically re-pairs, or overwrites an existing capture/profile file.

## Profile contract

Format version 1 is fixed to 320 × 240 MSB-first RGB565 in unchanged native
sensor coordinates. The USB-down LCD preview reflects X; do not use LCD pixel
coordinates in a profile. The template captures immutable driver context as
`image_controls`: hmirror, vflip, brightness, contrast, and saturation, in that
order. Application/cold reload rejects a mismatch with the running camera. Do
not edit that context to disguise a changed image.

The template also binds `device_identity` to the provisioned monitor. A file for
another logical device cannot apply. The remaining fields are
`hardware_profile`, `geometry`, `camera`, and `regions`. `geometry` is a 1–96
character owner-assigned identifier using ASCII letters, digits, `.`, `_`, `-`,
and `/`; it identifies the camera/panel/mount/tray arrangement but cannot detect
physical movement. `camera` contains Boolean `auto_exposure`, `auto_gain`, and
`auto_white_balance`, plus integer `exposure_code` and `gain_code` within the
limits above.

`regions.digits` contains three `[x,y,width,height]` native pixel boxes in panel
reading order. For the fixed USB-down reflection, their native centers run right
to left. Adjacent boxes must overlap vertically. `status_led` and
`water_quality_led` are separate boxes. All five are half-open, at least 4 × 4,
inside the source, and pairwise disjoint. These are image regions, not decoded
states, units, confidence thresholds, or proof of an optically valid profile.
Unknown/duplicate keys, ambiguous types, unsupported context/version, embedded
NUL, excess nesting, and invalid regions cannot replace the selected profile.

The optional `digit_segments` field contains three arrays in digit reading
order. Each has seven entries in `a,b,c,d,e,f,g` order: top, upper right, lower
right, bottom, lower left, upper left, and middle, as seen on the actual panel.
An entry is either `null` for unknown geometry or four `[x,y]` corners following
the perimeter in either winding. Corners identify native pixel centers and form
a strictly convex quadrilateral inside that digit's rectangle. Distinct segments
may share an edge but cannot overlap internally. Concave, crossed, degenerate,
fractional, or out-of-bounds polygons are rejected before camera application.
The renderer uses these same saved points and the same crop/X reflection as the
image; no axis-aligned substitute is drawn around a marked bar.

The [recognizer](panel-recognition.md) requires all seven positions for each
nonblank character, including the bars that must be verified unlit. A partial
alignment profile alone cannot establish OFF or PF. Mark visible bars from
inspected images. Review dark positions against visible bar outlines or the
adjacent font geometry; inferred positions remain provisional until exercised
with characters that light them. Marking all positions is not evidence that PF
has been physically tested. `null` means unknown position, not evidence that a
segment is off. No automatic seven-segment layout or recognized character is
inferred. Old rectangular profiles remain valid. Canonical readback omits
`digit_segments` when all entries are unknown. The template has empty segment
slots, and formatted private files may be up to 8192 bytes; the client compacts
them into the separately bounded device request.

## Runtime and failure behavior

`monitor_calibration` owns one bounded command slot. HTTP/USB callers validate
complete requests and wait at most eight seconds; the camera owner executes
sensor/flash operations between leases. Requests bind to the boot session and
expected current revision; saves also compare the expected durable revision.
HTTPS also binds queued work to the verified pairing revision and checks it
again before camera/storage work starts. Re-pairing cancels queued old-owner
mutations; already-running hardware work can only have its outcome read back.
There is no automatic retry. An already-running operation may finish after a
caller disconnects or times out. Read `status` before deciding what happened.
`operation_pending` distinguishes an in-progress command from its final result;
saved readback stays unconfirmed while an operation is pending. Queued camera
changes also suppress an apparently applied profile until work is resolved.

Camera application disables automatic loops while writing and checks manual
register readback. An I/O failure attempts restoration; failed restoration
blocks capture until a successful control application. Every attempted write
starts a new control generation and discards two distinct post-write sources, as
well as any queued pre-write source. Settling is a configured policy, not a
measured integration-time guarantee. New frames and private snapshots carry that
generation; the client rejects a mismatch with request-time inspection.

The selected profile becomes active only after a matching fresh frame. Invalid
replacement preserves the old profile; a failed sensor transaction cannot leave
a mismatched profile active. Alignment cropping and its outline are copied with
each preview source and retain normal DMA/freshness rules.

`monitor_cal` holds one complete versioned JSON blob under namespace
`calibration`, key `profile`. A successful native NVS commit and exact readback
establish the durable revision. Failed/unconfirmed writes preserve the last
confirmed cache and block further saves until restart/readback resolves the
actual record. They do not report `saved:false` as proof nothing was written.
Uncertain results use `confirmed:false` and nullable outcome fields; `saved`
readback is explicitly unconfirmed while durable state is unresolved. Other
settings, pairing, identity, and partitions are untouched; no erase fallback or
automatic replacement of incompatible data exists.

The complete JSON request/record bound is 2048 bytes, depth eight, with a
384-token parser precheck. Two fixed storage workspaces and runtime JSON
allocations use PSRAM; hooks are installed once before JSON consumers start. The
wire operations are 9–14 (status, camera, apply, align, save, saved).
Authenticated HTTPS permits these and read-only inspection; network setup,
pairing, and reconnect mutations remain USB-only. Its body bound is one
3105-byte framed packet, while the existing header/session deadlines remain.

Native tests execute production validation, control transactions, queued
application, and persistence at SDK/display/NVS boundaries. Windows tooling
tests use real localhost TLS/HTTP with fictional peers, including lost replies
without duplicate writes. Polygon coverage includes all 21 segments, invalid
geometry, unknown bars, reflected/sloping outlines, durable readback, and cold
reload. These automated checks do not establish physical optical quality,
enclosed behavior, or resource margins.

## Physical trial: 2026-11-11

The segment-outline candidate was built with ESP-IDF 5.5.5 and installed through
the compatible USB updater. Existing identity, Wi-Fi settings, and pairing were
retained. The owner confirmed the actual panel showed OFF, with Water Quality
green and Status unlit. On the preceding camera-control candidate, remote manual
exposure/gain adjustment reduced the initial clipped halos; two dark-scene
samples had separated strokes and no fully white-clipped character pixels.
Room-lit samples 37 seconds apart also retained the visible strokes. Final
shrouded optics remain unverified.

The provisional profile marks the 14 segment bars visible in OFF. Seven
unobserved positions remain unknown. The owner confirmed that the O's six
separate outlines were clear, followed the slanted bars, and could be aligned;
the label was readable. This demonstrates the guidance view, not a recognized
character or completed recognition calibration for other panel states.

Paired Wi-Fi application and readback matched the profile. After explicit save
and a supply-side disconnect of at least five seconds, a new boot loaded the
same durable revision, camera modes/values, all regions, and every marked
segment corner. The owner saw PROFILE APPLIED before the first post-boot client
inspection. Capture/preview counters advanced with zero reported capture
failures. A separated LED reference was selectable from the reloaded geometry,
then normal preview was restored. Startup and local viewing did not require a
running computer helper; a remote command selected the alignment view.

During the desk polygon-command trial, the lowest observed free internal memory
was 18,528 bytes against the 16,384-byte trial target. Observed minimum free
main and display task stacks were 2,516 and 3,880 bytes. These are sampled
workload measurements, not reserves for recognition, MQTT, or OTA. The exact
candidate ELF SHA-256 was
`cb84191c9ab33a6934da4415ea57760bc6382d40ed9812bf05ef20069594f464`.

Cable handling may have shifted the assembly during the power-cycle trial, so
that result establishes persistence rather than mechanical repeatability. Final
carrier/shroud geometry, remaining segment positions, dark/enclosed optics, and
repeatable refitting still require their later acceptance work.
