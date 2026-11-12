# Browser calibration on Windows

The local editor requests camera snapshots over paired Wi-Fi and lets you
correct panel regions and individual segment corners while the monitor stays
fixed. It uses the existing [calibration API](calibration.md); MQTT, Home
Assistant, and OTA are not required. Owner credentials stay in the Python
helper. The browser receives the images, profiles, and readback it needs.

A mounted OV3660 Sense/Round Display trial with Windows Edge verified Wi-Fi
snapshots, manual camera-control readback, computer-only region/segment
correction, corner dragging and Undo, and explicit Apply/Save/export. The owner
confirmed alignment on the round display, and dark-room OFF images retained
separated strokes.

With the editor closed, a supply-side power cycle restored the same saved
profile, manual controls, all five regions, and every marked corner. The owner
saw PROFILE APPLIED before post-boot inspection; authenticated reads established
a new boot and advancing capture/display counters. The trial covered the 14 bars
visible in OFF; seven unobserved positions remain unknown. Other panel states,
final shrouded optics, and combined recognition/MQTT workloads remain
unverified.

## Start the editor

Use Python 3.12 and the [bundle's pinned requirements](firmware-bundles.md), an
existing confirmed owner file from [setup](device-setup.md), and the selected
monitor's current IPv4 address. The example address is fictional:

```powershell
$profile = "xiao-esp32s3-sense-ov3660-round-display"
python tools/calibration_editor.py --address 192.0.2.10 --profile $profile --trust-file local/owner.json
```

In an extracted bundle, omit `tools/`. The bundle includes the helper and its
static editor assets. `--bundle PATH` additionally requires the exact selected
running build. Without it, certificate, hostname, logical identity, hardware
profile, and calibration capability are still verified. Select another device by
restarting the helper with its explicit address/trust; the web page cannot
change the connection target or access the owner file.

The helper prints and opens its `http://127.0.0.1:PORT` page with a per-run
access fragment. Use that complete link and keep it private while the helper
runs. The access value is not a device credential and is not exposed in public
HTML. The helper listens only on loopback, choosing an available port unless
`--web-port` is specified. `--no-browser` leaves opening the printed URL to you.
Keep the helper running; Ctrl+C stops it. Node/npm are development tools and are
not needed to operate the editor.

## Capture and edit a draft

1. Choose **Read monitor state**. The editor reads both current and saved
   calibration, retaining any existing local edits. Revisions and storage
   uncertainty are shown separately.
2. Choose **Capture snapshot**. Images are requested individually, with source
   age at transfer and time since receipt shown. Reading state, moving an
   outline, or waiting does not refresh those pixels. A changed context marks an
   earlier image until you capture again.
3. Select any of the three digit regions or either LED region. The displayed
   image and overlays use the USB-down orientation. **Draw region** marks a
   rectangle; **Move region** drags it. Moving a digit carries its marked
   segment corners with it. Numeric Left/Top/Width/Height controls use the same
   visible image axes. Resizing retains the inspected segment positions for
   validation.
4. For a digit, choose segment `a` through `g` and **Mark four corners**. Click
   consecutive perimeter corners of the actual visible bar. Drag a corner, edit
   its numeric X/Y, or select its corner number and use arrow keys. Arrows move
   one pixel; Shift moves ten. **Set unknown** clears only that bar's geometry;
   unobserved bars are never filled automatically.
5. Use **Undo edit** to reverse a draft edit. Escape cancels an in-progress
   marking or drag. **Image scale** offers a complete fitted view or larger
   2×/3× pixel scales; larger images can scroll within their frame. Snapshots
   use crisp, unsmoothed pixel edges at every scale, including fractional Fit
   sizes. Changing scale preserves the captured image, outlines, and draft.

Refreshing compatible imagery preserves draft geometry and undo history. Regions
must fit inside 320 × 240, remain separate, and keep digit reading order.
Segment polygons must be convex, fit their digit, and have no interior overlap;
shared edges are allowed. Errors keep Apply disabled. These overlays express
owner-measured geometry, not recognition or proof of physical alignment.
Exported profiles retain native sensor coordinates; the editor handles the
USB-down conversion for both region edges and pixel-center corners.

## Tune the camera, Apply, and Save

Exposure and gain inputs use the device-reported **driver-code** bounds, not
microseconds or dB. Turn off the corresponding automatic checkbox to enter a
manual value. White balance has its own automatic checkbox. Field edits are
local until **Apply camera settings**; readback displays the resulting settings.
Automatic-mode codes are cached values, not live measurements.

A camera change clears active calibration and invalidates the old snapshot. The
draft's geometry is retained. Capture again in the actual lighting and inspect
separated strokes, LED visibility, clipping, and halos. If another client or a
restart changed context, **Use current camera settings for draft** explicitly
adopts the read-back camera controls after a new capture. A changed image
orientation or another device identity cannot be disguised this way; start a
matching draft and remeasure. A profile opened with different camera settings
must have those settings explicitly applied and inspected, or adopt the current
settings, before geometry application.

**Apply calibration** sends the complete valid draft temporarily and waits for
matching post-settling application readback. It does not save to flash. Select
**Show applied region** after Apply to inspect the updated outlines on the round
display. **Save on monitor** is enabled only for a confirmed applied profile
matching the draft that differs from the confirmed durable record. It explicitly
saves and checks the saved revision/profile. A compatible saved profile then
reloads independently through the existing firmware calibration behavior. The
controls show whether the draft is local, temporarily applied, or matches saved
readback.

Before a write, the helper rereads context and rejects an outdated browser
intent. Device requests retain native boot/current-revision guards, and Save
also compares the durable revision. A restart, changed revision, interrupted
request, or lost reply keeps the draft and requires **Read monitor state**
before further device changes. No mutation is repeated automatically. Reading
the result is separate from deciding to apply or save again.

## Files and independent operation

**Export draft** creates a named `.json` file in `local/calibration/` by
default, or the calibration folder under an explicit `--private-root`. Existing
files are never replaced. Choose the exported filename and **Open file** to
recover a draft, or **Use saved profile** to copy confirmed device storage into
the draft. Neither operation applies anything. Replacing unsaved edits asks for
confirmation; export them first if needed. Drafts and snapshots otherwise live
only in memory and are not automatically written to browser storage or disk.

**Show applied region** selects the monitor's local alignment view for the
chosen element. It shows applied geometry, which may differ from an edited
draft. Choose **Normal preview** to restore the ordinary display before leaving
if desired. Closing the page or helper sends no device shutdown/reset and does
not erase settings, undo a temporary application, or stop independent capture.

## Local helper boundary

The helper serves an explicit asset/API allowlist, checks the exact loopback
Host and same-origin requests, requires the random per-run launch token, and
sets no-store and restrictive content/frame headers. It exposes no arbitrary
file server, target proxy, device credential, or public bind option. Up to four
HTTP handlers share one serialized device request; extra concurrent work is
rejected. JSON requests are bounded to 16 KiB, private profile files to 8192
bytes, and file listings to 100 names. Device operations retain their existing
wire/request deadlines and geometry/storage validation. Snapshots use the
existing CRC/source-generation checks and are not a continuous stream.

The local HTTP helper is intended for the owner's computer and is not a
network-hosted service. Loopback does not isolate it from other software running
under the same account. The existing paired TLS verification remains in force
between helper and monitor.
