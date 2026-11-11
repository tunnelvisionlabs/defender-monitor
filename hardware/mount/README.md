# Mount and light shroud

This directory contains editable fit coupons, a rotating display tray, a first
full carrier prototype, and a measured assembly reference. The V01 carrier's
gross fit passes, with placement play requiring fine alignment. The V02
45-degree tray/recess interface awaits its fit print. The complete light shroud
remains unmodeled. OpenSCAD 2021.01 is used for these models; they need no
external libraries. Further geometry follows the physical measurements and
optical trials in [hardware notes](../../docs/hardware.md). Keep editable
sources here and development exports in ignored `exports/`.

## Intended result

Hold the complete XIAO ESP32S3 Sense, camera, and Round Display assembly at a
known location and orientation over the Defender panel. Provide a full shroud
that excludes external light, including seams and cable openings. Tool-free
removal and reinstallation must return the camera to a repeatable position
without requiring recalibration. The owner permits fine physical adjustment
using a local live-image/expected-outline aid from the existing saved
calibration; that aid is now implemented. Installed precision adjustment proved
difficult, so computer-side profile corrections are also essential. Geometry
changes still require calibration review, and repeatable refitting remains
unverified.

Keep the assembly non-intrusive and serviceable: retain access to RO controls
and service points through a removable design, avoid permanent RO modifications,
provide cable strain relief, and preserve USB/recovery access. Account for the
display's usability, antenna clearance, heat, moisture, and reflections inside
the shroud. An opaque enclosure alone does not prove stable image quality.

## Current design inputs

The owner's panel photograph has a **ROC-DHD-2.0** face marking. This records
the visible label, not a verified internal controller or enclosure revision. The
measurements and fit reports below apply to that supplied assembly.

The owner verifies the **USB-down** preview and requests this orientation so a
shroud around the indicator region can leave all Defender buttons exposed.
Prefer this simpler footprint over adding button mechanisms; captive manual
extensions remain a fallback only if the measured design must cover a button.
Physical fit and full light exclusion still need verification.

The proposed lens-to-panel target is **39–42 mm**. The owner reports comfortable
full-frame coverage of the three-character display and both LEDs, allowing the
verification display to retain the complete image. This is a working placement
target, not a measured manufacturing/seating tolerance. Clean desk behavior was
accepted provisionally to proceed with prototyping; the initial shielded
30-second trial was deferred. On November 11, mounted lights-out testing showed
large halos and clipped characters. Manual exposure/gain tuning is now an
explicit calibration requirement before accepting the dark/shrouded optical
result. Numeric field of view, actual cable clearance, panel mounting datums,
and final enclosed optical/thermal behavior still need their corresponding
measurements. See [preview and optics](../../docs/preview-and-optics.md) for
orientation changes, trial evidence, and remaining checks.

A steady temporary camera support is unavailable. The first printed carrier now
supports development calibration trials. Remaining carrier/bevel work and
detailed measurements are paused at the owner's request; a provisional profile
has been applied, saved, and cold-reloaded over Wi-Fi. Establish the final
profile after the carrier/shroud geometry settles.

### Candidate upper-right screw anchor

The latest owner photograph shows an existing screw at the upper-right white
enclosure corner, beside the raised panel rim. The owner confirms that a **1.0
mm thick tab** beneath that screw would not interfere with tightening. Use this
owner-confirmed fit constraint as the initial coupon thickness; retention
strength and remaining thread engagement still need verification. The owner
reports that the controller is mounted behind the cover, which has multiple
retaining screws. The upper-right screw is captive and remains in the cover. The
tab must therefore be an open-ended fork, inserted downward from above or
leftward from the right. The owner confirms that a spring behind the panel
allows the printed coupon to slide in and out without turning the screw once the
screw is set appropriately. Initial screw adjustment is distinct from routine
removal. The owner measured the smooth shaft diameter as **4.1 mm** and the head
diameter as **8.1 mm**. Measurement uncertainty was not specified. Seating
geometry and available insertion travel remain to be measured. Select the
fork-slot clearance using a printed coupon rather than assuming a nominal 4.1 mm
slot will slide freely around the measured shaft.

With the head seated, the owner measured **7.1 mm** from its top edge to the
outer housing's top edge, and **6.3 mm** from its right edge to the outer right
edge. The owner confirms that both references are the **outer flange edges**,
rather than the raised panel rim. Adding the calculated 4.05 mm head radius
places the shaft center **11.15 mm below the top flange edge** and **10.35 mm
left of the right flange edge**. These derived coordinates retain the
uncertainty of the original measurements; their extra decimal place is
arithmetic, not additional measurement precision.

The owner reports unobstructed insertion from above and from the right. A lip is
**6.0 mm left of the head's left edge**, and another is **4.9 mm below the
head's bottom edge**. Both lips are beveled, and their height/profile remain
unmeasured. These distances bound the first coupon's nominal footprint; they do
not yet define usable locating contacts.

Use the fork directly for the next carrier prototype, with locating contacts
against measured enclosure surfaces to prevent rotation. Loaded retention and
repeatability still need verification. A fixed base with a separately detachable
carrier remains an option if the full carrier cannot use that path reliably.
Keep the thin clamped section short and supported by thicker geometry where
space permits; its actual stiffness and holding behavior need printed fit/load
checks.

The local fork and guide trials below establish insertion for those pieces. The
raised bevel profile remains approximate; check clearance with the long carrier
rather than inferring the profile from the photograph. Screw removal and a
free-screw length measurement are not needed.

Use the measured corner geometry to choose locating surfaces; a single screw's
clamping friction must not be the only feature establishing camera orientation.
Full carrier and optical fit remain separate checks.

The owner reports approximately **23 mm from the screw-seat flange face to the
machine behind it**. Use **20 mm rearward guide depth** for the next trial,
leaving nominally 3 mm before the machine; the guides do not hook behind or
contact that machine. The flat flange face extends approximately **20 mm from
the top and right edges** near the screw. Face contacts must remain inside that
corner border. Outside the flange, the owner confirms room for guides
approximately **25 mm from the corner** on each edge. At that distance, contact
on the front face would encounter the bevel, so route the longer rails outside
the flange instead. These are approximate owner inputs; a printed guide fit must
establish actual seating and available insertion travel.

### Panel layout and camera aim point

Use the outer flange edges as the common layout reference. In the installed
front view, measure horizontal distances leftward from the right flange edge and
vertical distances downward from the top flange edge. These mechanical layout
coordinates are separate from native sensor/calibration coordinates.

The owner measured one rectangle enclosing the complete three-character display
window and both LED lenses, excluding the printed labels:

| Layout input                                | Owner-reported value |
| ------------------------------------------- | -------------------- |
| Top of rectangle below top flange           | 51 mm                |
| Right of rectangle left of right flange     | 55 mm                |
| Rectangle width                             | Approximately 39 mm  |
| Rectangle height                            | Approximately 33 mm  |
| Rectangle bottom to top of POWER press area | Approximately 7 mm   |

The resulting rectangle spans 55–94 mm left of the right flange and 51–84 mm
below the top flange. Its calculated center is **74.5 mm left / 67.5 mm down**
from those edges, or **64.15 mm left / 56.35 mm down from the screw center**.
Use approximately **64.2 mm left / 56.4 mm down** for the initial layout; these
are calculated offsets from approximate measurements, not locating tolerances or
accepted calibration regions.

Start with the camera axis aimed at that rectangle center and verify actual
framing on the printed carrier. The owner measured the lens center while looking
at the **camera side with USB down**: **20.2 mm from the display's outer left
edge** and **40.4 mm below its outer top edge**. With the initial 43 by 43 mm
stack envelope, the lens is 1.3 mm left and 18.9 mm below the envelope center in
that rear view. The installed front view reflects horizontal offsets: place the
**screen center 1.3 mm left and 18.9 mm above the lens axis**. This puts it
approximately **75.8 mm left / 48.6 mm down** from the flange datums.

The POWER press area's top is approximately **91 mm below the top flange**. The
bare 43 mm screen projection ends approximately **70.1 mm below that flange**,
leaving about **20.9 mm** vertically before POWER. Holder walls, USB plug/cable,
and finger access still need their physical clearances; this projection does not
establish that the complete enclosure fits.

The owner confirms that the earlier **28.7 mm** depth is from the screen's front
face to the lens front. The flat indicator-panel face projects approximately
**24 mm forward** from the flat white screw-seat surface. At the provisional
**40.5 mm lens-to-panel** target, the lens front is therefore approximately
**64.5 mm forward of the screw-seat plane**, and the screen front is
approximately **93.2 mm forward**. Over the accepted 39–42 mm optical target,
those depths are 63–66 mm and 91.7–94.7 mm respectively. These values position
the reference assembly.

The owner measured **8.4 mm from the screen front to the flat open ends of the
mounting bosses**, where the tray will contact them. This places that mating
plane approximately **84.8 mm forward of the screw-seat plane** at the initial
40.5 mm optical target. The absolute depth retains the uncertainty of the 24 mm
panel step and the chosen optical target.

### Measured assembly reference

[measurements.scad](measurements.scad) holds the owner-reported layout inputs.
[mount-layout.scad](mount-layout.scad) derives the target pose shared by the
carrier and [assembly-reference.scad](assembly-reference.scad). The latter draws
reference geometry only, not a printable carrier:

- Gray L: outer top/right flange datums, with the captive screw at their
  measured offset. It is not a complete housing outline.
- Blue rectangle: the indicator bounding rectangle on its measured face plane.
- Green wire envelope: initial round-screen/stack envelope and depth. It does
  not describe PCB details or retaining surfaces.
- Orange point/line: lens-axis reference and provisional 40.5 mm panel spacing.
- Purple ring: tray/boss contact depth; it does not register the three-pin
  pattern's orientation to the USB-down view.
- Dashed brown line: POWER's top height only; its width remains unmeasured.

The export helper also creates front and oblique reference PNGs under ignored
`exports/`. Both views render with OpenSCAD 2021.01 and were visually inspected.
The shared-data change leaves all three prior fork STLs byte-for-byte unchanged.
The tray/recess trial below verifies local retaining-surface fit. Complete
carrier USB/antenna clearance still needs its physical check. The owner's tray
direction replaces a screwed or clipped board cradle for this prototype.

### Circular tray and adjustable orientation

The owner requests a circular tray with three locating pins entering the Round
Display's existing screw holes. Seat the tray in a circular recess in the
shroud/carrier and permit rotation during initial alignment. The prototype
requires no screws joining the display to the tray and no pull-resistant latch;
the owner expects it to remain undisturbed in service. Preserve the stock camera
pose and keep the screen visible. Use the circular mating seat to establish
depth and support the tray rather than using the locating pins as axial stops.

Set the tray angle using live preview before calibration and provide a simple
orientation reference mark. Keying the tray to the shroud is deferred until the
correct orientation is established. A rotationally unique final fit remains
available for the later refit work. Since the lens is offset 18.9 mm vertically
from the screen center, rotating the tray also moves the lens axis in the panel
plane; verify framing at the chosen angle. The prototype's adjustable fit does
not yet establish refit/calibration repeatability.

The [official Round Display resources][round-display-resources] provide v1.0 and
v1.1 Eagle PCB archives. Both use the same J6/J7/J8 mounting pad centers in
their native PCB coordinate frame:

| Pad | X (mm)  | Y (mm)  |
| --- | ------- | ------- |
| J6  | 11.811  | -15.621 |
| J7  | -11.811 | -15.621 |
| J8  | 0       | 19.431  |

The calculated center distances are **23.622 mm** between J6/J7 and
approximately **36.988 mm** for either other pair. These are vendor nominal
references, not measurements of the owner's board; orientation relative to the
USB-down camera-side view still needs checking. The `H1P-3.5/2.2MM-PASTE`
package declares a 2.2 mm PCB drill and 3.5 mm pad diameter. That does not
establish the usable opening or depth of a fitted threaded boss. Select pin
diameter, engagement length, support lands, and tray cutouts from the actual
assembly and a fit print.

The inspected archive SHA-256 values are
`798177b2f194dfc361063bb2303a32555349091b856ee4e1ada1467703694389` (v1.0) and
`646ba5b922cbc686e8278a3a05a66cf2a9e1f2132a9b4433ae94a4e41a66cbe4` (v1.1). Raw
vendor files remain in ignored reference storage; the model has no build-time
download dependency. The first tray fit prototype below uses this nominal
pattern; the owner subsequently confirmed the physical three-pin fit below.

The owner describes the actual mounting features as tall nut-shaped bosses. The
owner reports that **2.5 mm usable depth works**, while the opening is only
estimated at **about 2 mm**. These reports do not identify a thread size or a
final locating-pin diameter. After printing the keys, the owner selected **1.6
mm as the best-fitting nominal pin**. The tray uses the same
[locating-pin.scad](locating-pin.scad) geometry and 2.0 mm engagement length as
that gauge. This is a prototype fit choice, not a measured boss bore or final
manufacturing tolerance.

[round-display-resources]:
  https://wiki.seeedstudio.com/get_start_round_display/#resources

### Initial square-seat fit: V01

The first circular tray used three short support tabs/locating pins and a flat
recess shoulder. The flat support lands meet the boss ends. There are no screws,
snap latches, or rotational keys. Small engraved reference marks aid alignment.
These are the original trial dimensions; current sources contain V02 below.

| Prototype choice                              | Nominal value |
| --------------------------------------------- | ------------- |
| Tray outer diameter / central opening         | 50 / 44 mm    |
| Tray thickness                                | 2.4 mm        |
| Three support-land diameters                  | 3.0 mm        |
| Pin diameter / projection above tray          | 1.6 / 2.0 mm  |
| Recess diameter / depth                       | 50.4 / 2.6 mm |
| Recess ring outer diameter                    | 56 mm         |
| Shoulder thickness / through-opening diameter | 1.6 / 47 mm   |

The radial diameter allowance is 0.4 mm and axial allowance is 0.2 mm. These are
chosen PETG fit trials. The support lands and tabs were selected for the fit
print rather than derived from measured component keepouts. The center opening
clears the initial round-screen envelope except at the three mounting tabs.

On November 10, 2026, the owner confirmed that the printed pair **fits and
rotates, with no interference**, answering the checks for simultaneous pin
entry, boss-end support, shoulder seating, hand rotation, and clearance from
electronics, the camera ribbon, and the USB plug. This accepts the local
prototype interface on the stock assembly. It does not establish loaded carrier
retention, final enclosed antenna clearance, or calibration repeatability.

### Matching 45-degree tray and recess: V02

On November 11, 2026, the owner reported difficult support removal from the
carrier's square circular seat and requested matching 45-degree bevels. The
shared [display-tray.scad](display-tray.scad) now provides that interface, used
by the small [tray-fit.scad](tray-fit.scad) coupon and the carrier. This
revision needs a new matched tray and seat; V01's flat-seat fit does not verify
it.

The tray's outer radius increases from 23.3 to 25.0 mm over its first 1.7 mm of
height, followed by the remaining 0.7 mm straight rim. The seat has a matching
cone from radius 23.5 to 25.2 mm over 1.7 mm, starting 1.8 mm from its rear
face. Their nominal cone intercepts preserve the seated tray front at 4.0 mm
from the seat rear, 0.2 mm below its lip. The vertical collar retains 0.2 mm
radial clearance; that allowance is not added to the bearing cone, where it
would change seating depth. The 44 mm central opening, mounting-pin locations,
1.6 mm pin diameter, 2.0 mm pin projection, and boss contact depth remain
unchanged. Actual printed depth and rotation still need verification.

The helper exports **`exports/tray-fit-bevel.stl`**, containing both loose
pieces, plus separate `tray-fit-tray.stl`, `tray-fit-seat.stl`, and a preview.
Print the pair at 100% in black matte PETG, with 0.20 mm first/subsequent
layers, solid fill, and **no supports**. Keep the supplied orientations: tray
pins up, seat front lip on the bed. This tests the same seat overhang direction
as the carrier. The tray is 4.4 mm tall including pins; the seat is 4.2 mm tall.

After cooling, turn the seat over so its wide opening/lip faces upward. Check
that the tray seats on the bevel, sits approximately 0.2 mm below the lip, and
rotates without rocking or binding. Check this small pair before reprinting the
whole carrier. Adjust the relevant CAD dimension if needed rather than scaling
the part and changing pin spacing. The body still uses support for its elevated
fork and projecting frame joins; the bevel addresses the circular interface.
This revised print fit remains pending.

Export checks cover connected closed pieces, the pin pattern, matching cone
slopes, nominal seated depth, and mating-region overhangs no steeper than 45
degrees in both print orientations. They do not establish actual print quality.

### Pin-fit keys for the display bosses

[pin-fit.scad](pin-fit.scad) creates five separate keys in one STL, with pin
diameters **1.2, 1.4, 1.6, 1.8, and 2.0 mm** engraved on their handles. Each pin
projects **2.0 mm above its base**, including a 0.2 mm tapered lead-in. This
leaves 0.5 mm of the reported usable depth unused. These are chosen trial
dimensions, not verified boss dimensions. The short straight shaft models the
same upright print orientation intended for the tray pins.

The export helper generates `exports/pin-fit.stl` and its preview along with the
existing artifacts. Print the five keys together, flat at 100% scale in the same
black matte PETG, with 0.20 mm first/subsequent layers, solid fill, and no
supports or raft. The base is 1.2 mm thick; total model height is 3.2 mm. The
pins are upright when printed. Handles and labels are identification/grip
features, not part of the final tray.

After cooling, test one key at a time with its handle pointing away from the
board center. Start with 1.2 mm and progress upward, using light finger
pressure. Record the largest pin that enters freely to its base without forcing
or screwing it in, checking all three bosses. Note any difference between
bosses, bottoming before the base seats, binding, or pin damage. Printed pin
diameter may be measured with calipers if practical. An accepted single-pin fit
still needs a later three-pin tray fit check against the actual hole pattern and
support faces. On November 10, 2026, the owner reported that the **1.6 mm key
fits best**. Actual printed pin diameter remains unmeasured; the later tray
print passed the three-pin fit check described above.

The five final keys are closed, consistently oriented solids with each pin
attached to its handle. The mesh check caught and corrected a small
extrusion/translation rounding gap at the original coplanar pin/base interface.
The source uses a 0.01 mm Boolean overlap to keep that join connected while
preserving the functional pin height.
[Export checks](../../tests/mount/test_exports.py) cover connected parts and the
chosen functional diameters; they do not prove printed dimensions or hole fit.

### First fork-fit coupon

[fork-fit.scad](fork-fit.scad) makes a 1.0 mm-thick coupon with an 11.0 mm-wide
round fork and a small handle extending 4.0 mm beyond the measured head toward
the entry side. Its nominal footprint stays inside the reported edge/lip gaps;
the rounded housing corner, lip bevels/height, and screw underside are still
unmodeled. Fork/handle dimensions and slot clearances are prototype choices, not
measured fit or strength guarantees. There are no locating stops or camera
attachment features yet.

Export the fork coupons, pin-fit keys, tray/recess parts, anchor/guide coupon,
carrier body, and assembly reference views. From the repository root:

```powershell
./tools/export_mount.ps1
python -m unittest discover -s tests/mount -v
```

`-OpenScad` selects a different executable path. The helper uses a temporary
source copy because OpenSCAD 2021.01's path handling failed on this workspace
with a `read_symlink` filesystem error. It copies the STL files and preview to
ignored `exports/` after every export succeeds. It never contacts a printer.

Use black matte PETG on the supplied P1S/0.4 mm nozzle. Print flat at 100%
scale, with 0.20 mm first/subsequent layers and solid fill, without supports or
a raft. Keep the variants identified by filename and measure actual thickness
and slot width after printing. Test the 4.5 mm slot first; use the
narrower/wider trial if that fit calls for it. These are chosen trial
clearances; the owner-reported first fit below supports carrying the 4.5 mm
nominal slot into the next prototype without establishing final tolerances.

The slot mouth faces down in the installed front view for insertion from above.
Rotate the coupon 90 degrees clockwise in that view to enter from the right.
Test the coupon alone: check that it can slide in, that the rounded seat reaches
the shaft, and that the cover remains seated while the tab is retained. Record
whether any screw turning is needed, along with interference, flex, head/slot
overlap, insertion direction, and any damage. A successful coupon checks this
local interface; the later located base must separately establish rotation
resistance and full carrier support.

OpenSCAD 2021.01 exported all three trial slots without warnings, and the
rendered default coupon was visually inspected. Independent mesh checks found
one closed, consistently oriented solid per STL, 1.0 mm thickness, positive
volume, and nominal plan bounds inside the reported edge/lip clearances for both
entry directions.

On November 10, 2026, the owner reported that the first requested 4.5 mm trial
printed and fits well. A spring behind the panel lets it slide in and hold
tightly without removing the captive screw. The owner further confirms that
insertion/removal needs no screw turning once the screw is set appropriately.
Actual printed thickness/slot width, insertion direction, refit cycle count, and
loaded carrier retention have not yet been recorded. This is owner-observed
local fit evidence; a complete carrier/shroud has not been tested.

### Anchor and outside-edge guide fit coupon

[anchor-fit.scad](anchor-fit.scad) exports the shared
[screw-anchor.scad](screw-anchor.scad) geometry, combining the accepted 1.0 mm
fork/4.5 mm slot with two outside-edge guides. It shares the exact 2D fork
profile through [fork-outline.scad](fork-outline.scad). The front arms are 4.0
mm thick, and their face contacts stay within the reported flat 20 mm corner
border. A 9.3 mm opening in the raised arms clears the 8.1 mm head; only the
thin fork enters beneath it. The top and right guides are each 6.0 mm long, 2.4
mm thick, and extend 20 mm behind the screw-seat plane, centered 25 mm along
their respective outside edges. Longer connecting rails run outside the flange.

Each guide has an initial 0.1 mm nominal edge clearance. This is a fit trial,
not a repeatability tolerance. The two guides can translate diagonally toward
both edges within the nominal 4.5 mm slot's clearance around the 4.1 mm shaft;
actual printing and flange-edge shape still determine seating. No rear hook,
machine contact, display load, or shroud is included.

The helper produces `exports/anchor-fit.stl` in print orientation and
`exports/anchor-fit-preview.png` in installed orientation. Print at 100% in the
same black matte PETG, with 0.20 mm first/subsequent layers and solid fill. Keep
the supplied orientation: the thick front arms lie on the bed, with the two
guides rising upward. **Enable supports from the build plate under the thin
fork**, which begins 3 mm above the bed. Inspect the sliced preview for that
support before printing; the guide walls need none. Remove the support without
thinning or bending the 1.0 mm tab. Do not scale the part to alter fit.

After cooling and support cleanup, insert down from above with the guides
outside the top and right flange edges. Check whether the fork seats under the
head, both guides reach their edges without binding or contacting the machine,
and the flat face contacts avoid the bevel. Remove and refit it several times
without turning the screw. Record any rocking, noticeable rotational play,
required screw adjustment, or interference before adding the long carrier.

On November 10, 2026, the owner confirmed that this trial **worked well** in
response to the insertion, seating, repeated refit, binding, rocking, and
machine clearance checks. This accepts the local anchor/guide interface for the
carrier prototype. It does not establish loaded retention or optical refit
repeatability.

Export checks require one closed solid, a 1.0 mm under-head region, rearward
guides outside the flange body, face contacts within the 20 mm flat border, and
20 mm maximum guide depth. These checks establish nominal geometry only.

### Carrier frame and physical fit

[carrier.scad](carrier.scad) joins the fitted anchor and circular tray seat with
a braced frame. The first body was **carrier-prototype-01** with a square seat;
the current **carrier-prototype-02** uses the matching bevel above. The anchor,
frame, rests, pin pattern, and intended seated tray position are unchanged.

The layout targets **40.5 mm lens front to panel**, with the screen center 75.8
mm left and 48.6 mm down from the flange datums. The intended tray rear is 82.4
mm forward of the screw-seat plane; its front/boss contact face is 84.8 mm
forward. These values derive from the approximate 24 mm panel step and the
reported stack depths, and need a complete fit check.

Two 8 mm-diameter rests meet the indicator-panel plane at 24 mm forward,
centered 103.2 mm and 48.4 mm left of the right flange and 45 mm down from the
top. Their nearest edges are 2 mm above the indicator rectangle. The rest
positions and 8 mm frame members are design choices, not measured component
keepouts or a strength rating. A riser above the screw raises the diagonal arm
before crossing the uncertain bevel. The rests brace the frame while the fork
retains it; the edge guides establish its in-plane location.

On November 11, 2026, the owner confirmed that the V01 fork and guides seat,
both rests touch, and the arm clears the bevel without rocking. The owner then
installed the stock assembly and powered it beside the Defender. Slight
placement play exceeds the alignment needed for calibration; gross fit passes,
while optical refit repeatability remains unverified. The requested local
alignment mode now shows a live crop with an expected fixed-element outline from
the saved profile, with a second separated reference to help reveal rotation.
This permits optional physical reseating without changing calibration; precise
profile corrections can instead be made from the computer with the mount fixed.
Neither approach independently certifies alignment or replaces refit testing.

The export helper produces `exports/carrier.stl`, `carrier-preview.png`, and
`carrier-front.png`. Previews add blue indicator, green screen, and orange axis
references; the body STL contains only the printable carrier. Its nominal print
bounds are approximately **110.1 × 79.6 × 105 mm**. Keep the supplied
orientation, with the recess lip on the bed and rearward flange guides pointing
upward. Use the same black matte PETG at 100%, 0.20 mm first/subsequent layers,
solid fill, and build-plate supports for projecting rib/rest joins and the
elevated fork. The circular seat now uses a 45-degree bevel. This follows the
general [orientation and support guidance][print-design]; actual slicer support
coverage and printed surface quality still need checking. Clean support from the
fork and frame without altering their fitted surfaces.

Fit the empty body first. Slide it down over the captive screw, checking that
the fork and guides seat, both panel rests touch, and the arm clears the bevel
without force or rocking. For V02, use the new matched beveled tray with the
stock assembly, set USB down, and rotate the tray until preview is upright. Keep
the stock camera pose. Check that all three character positions and both LEDs
fit with margin, measure lens-front-to-panel spacing, and check USB plug/bend
clearance, antenna routing, and physical access to the original buttons without
pressing them. Remove and refit the assembly a few times and report any framing
shift or looseness. Full light exclusion is the subsequent shroud work.

Record this prototype ID and its source revision with later calibration,
together with the chosen tray angle, actual cable, and fitted stack. The tray
remains freely rotatable, so return it to its reference mark before assessing
refit. Changes to carrier dimensions, tray angle, stock camera pose, board
stack, or panel invalidate the assumed geometry and need a new
framing/calibration check. Calibration checks device/image context, but cannot
automatically detect a physically changed mount or tray angle.

Authenticated read-only Wi-Fi checks on November 11 verified the installed build
and obtained two complete private 320 × 240 native-coordinate captures. Over
sampled checks 587 seconds apart, capture and preview counters advanced by 3,248
and 3,249 on the same boot, with zero reported capture failures. The observed
internal-memory minimum was 19,460 bytes. This is sampled progress evidence, not
a continuous optical or thermal acceptance trial. Raw status, addresses, device
identities, and captures remain in ignored `local/` storage. The captured
characters have pronounced halos/clipping with automatic exposure and gain
reported enabled. Those initial checks preceded manual-control and alignment
implementation. Subsequent provisional calibration and cold-reload trials are
recorded in [calibration](../../docs/calibration.md). Cable/bend and
button-access checks, actual lens spacing, guided refit accuracy, and enclosed
trials still need evidence.

CAD checks cover a connected closed body, unobstructed nominal viewing prism,
body height above POWER, panel-rest planes, bevel clearance below the panel
plane, matching cone geometry, and the derived optical target. These are nominal
geometry checks; the V02 bevel fit remains pending.

[print-design]:
  https://help.prusa3d.com/article/modeling-with-3d-printing-in-mind_164135

## Measurements before modeling

Start with enclosure views and a few coarse measurements to choose attachment
surfaces. Photograph the installed panel straight on and from an accessible
top/side angle, showing the housing lip, nearby obstructions, and existing
fasteners. Measure the outer white housing's face width, face height, and
front-to-back depth in millimeters, naming the edges used. Record the tool and
approximate uncertainty; inaccessible dimensions remain unknown.

The owner has digital calipers and a Bambu P1S with a 0.4 mm nozzle and black
matte PETG for prototypes. Mechanical attachment is preferred. Establish the
actual USB cable/plug and accessible locating surfaces before choosing the
retention geometry. Keep the existing stock camera pose. Detailed locating and
electronics retention measurements follow selection of the attachment approach;
photographs alone do not establish fit dimensions. Use a small fit coupon to
check the selected printed clearance before a complete carrier. Raw photographs
stay in ignored `local/`.

| Parameter                          | Evidence needed                                                                                  |
| ---------------------------------- | ------------------------------------------------------------------------------------------------ |
| Panel envelope and mounting datums | Actual Defender panel dimensions, surrounding clearances, and permitted attachment surfaces      |
| Observable region                  | Bounds and depth of every required display/indicator region                                      |
| Camera geometry                    | Sensor/lens identity, measured working distance, focus, field of view, and orientation           |
| Board stack                        | Assembled dimensions, connectors, cable bend space, and display access                           |
| Light exclusion                    | Seam overlap, cable entry, panel contact surface, and candidate opaque material                  |
| Attachment repeatability           | Seating/retention method and measured pose changes after removal                                 |
| Thermal and service space          | Measured temperature, ventilation compatible with light exclusion, antenna clearance, and access |
| Printing                           | Chosen material, process tolerances, orientation, fasteners, and fit allowances                  |

Do not substitute guessed dimensions. Record units and coordinate datums with
the model, and relate its revision to compatible camera calibration. Decide
material and sealing details from the actual installation conditions.

## Acceptance when a model exists

Verify fit on the actual panel and assembled boards. Check full region coverage,
focus, reflections, and readings under changed external lighting. Repeat removal
and reinstallation, inspect cable strain and service access, and record
sustained temperature/power behavior inside the completed shroud. Keep private
photos and raw trial logs in `local/`; publish only sanitized measurements and
conclusions.
