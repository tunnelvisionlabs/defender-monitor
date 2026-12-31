# Tests

The camera host suite compiles the production `monitor_camera.c` with the pinned
camera/JPEG public headers and fakes for SDK camera, GPIO, clock, random, and
PSRAM boundaries. It exercises frame ownership, new unchanged scenes, cached or
malformed input, initialization failures, timeout, and historical progress. It
does not emulate the sensor, DMA, real timeouts, or physical image quality.

The preview suite executes production scaling, display composition, fixed-slot
handoff, freshness, and recovery. Its external fakes provide clock, heap,
critical-section bookkeeping, and the native LCD transfer boundary. A borrowed
canvas must remain immutable until a simulated completion; tests deliberately
delay completion while capture submits newer frames. The suite also covers
source-byte reuse, frame/session provenance, initial allocation failure,
initialization delay/retry, stale queued frames, and capture/display errors. It
does not execute the native LCD/SPI wrapper or real task/interrupt scheduling;
those require target compilation and physical acceptance. See
[preview and optics](../docs/preview-and-optics.md).

The recognition suite executes the production segment decoder and observation
lifecycle with independently labeled fictional RGB565 images. SDK clock, heap,
and critical sections are external boundaries. PF/OFF sequences cover fault
entry, dark phases, uncertainty, recovery confirmation, unchanged fresh scenes,
stale/replayed input, unknown geometry, and resource failure. No frames or
private calibration are retained in the tests. These checks do not validate real
PF appearance; the explicitly selected read-only
`tests/hardware/panel_recognition.py` trial records actual panel evidence
separately. See [recognition](../docs/panel-recognition.md).

First configure/build firmware with the pinned SDK so its lockfile resolves the
managed headers. Then use CMake and a host C11 compiler (GCC or Clang):

```powershell
cmake -S tests/host -B .cache/host-tests -G Ninja
cmake --build .cache/host-tests
ctest --test-dir .cache/host-tests --output-on-failure
```

Windows execution was checked with the official Zig 0.15.2 distribution's
`zig cc` (Clang 20.1.2). If using that compiler, set its path explicitly on the
first configuration:

```powershell
cmake -S tests/host -B .cache/host-tests -G Ninja `
  -DCMAKE_C_COMPILER="C:/tools/zig-0.15.2/zig.exe" `
  -DCMAKE_C_COMPILER_ARG1=cc
```

The path is an example. No compiler is installed or downloaded by tests. The
suite uses the actual camera public types instead of maintaining a duplicate
camera API. Each CTest scenario is a fresh process, matching the component's
once-per-boot initialization contract. Fakes enforce SDK buffer borrowing and
invalidate returned pixels; they do not replace capture validation logic.

See [testing guidance](../docs/testing.md) for coverage policy and
[camera capture](../docs/camera-capture.md) for physical acceptance.

The Python distribution suite consumes real firmware/bootloader/partition-table
outputs and exercises the production bundle creator and verifier. In the pinned
SDK Python environment, after a fresh build, run:

```powershell
python -m unittest discover -s tests/tools -v
```

It checks generated USB/OTA contents, SDK-derived addresses, exact application
identity, protected regions, image/partition integrity, malformed write plans,
and rejection without replacing existing output. Set `MONITOR_TEST_BUILD` to an
absolute path when testing a build outside `firmware/build`. These tests never
open a serial port or contact a device. See
[bundle use](../docs/firmware-bundles.md).

OTA host tests also consume that real SDK build, derive fictional owner
metadata, and generate a checksum-valid incompatible-contract image using pinned
esptool. When using an alternate build, configure the host suite with
`-DMONITOR_TEST_BUILD=ABSOLUTE_BUILD_DIRECTORY`; it initially defaults from the
environment variable and is retained in the CMake cache. The production OTA
controller runs with real SDK JSON/SHA libraries and external flash/network
boundaries. Python staging tests share the existing real TLS peer and exercise
the actual ephemeral image server, bundle validation, lost replies, and trust
failures. See [OTA staging](../docs/ota-staging.md) for the implemented workflow
and the separate physical acceptance limits.

Upload OTA cases exercise the same production worker and image verification with
a bounded producer mailbox, including fragmented descriptors, backpressure,
copied-buffer ownership, disconnects, digest failures, revocation, and
deadlines. HTTP-boundary cases reject unauthorized, mismatched, and oversized
streams before body intake. Real paired TLS peers cover the default Windows
command, both-slot activation, rollback, lost replies, interruption, and exact
result binding. Upload tests prohibit sender-side socket binds. They do not
establish physical Windows acceptance; run that separately with the Windows
firewall enabled and no sender inbound exception.

After installing upload-capable firmware, the opt-in Windows trial is
`python tests/hardware/ota_upload.py --help`. Run it from an unelevated process
with the explicit monitor/profile, a confirmed owner file inside its private
root, a distinct compatible candidate bundle, and a new private evidence
directory. The trial refuses elevated processes, disabled or unreadable active
firewalls, or an enabled inbound allow rule for its interpreter. Optional
`--require-standard-account` also rejects filtered administrator-group tokens.
It records exact-build activation and unchanged saved calibration/camera
controls using the production upload and activation clients. It never changes
firewall rules or launches an elevated process. A lost result requires read-only
status/receipt follow-up, not rerunning the trial.

The same Python command runs USB client boundary tests with fictional peers:
fragmentation, diagnostic separation, build/profile mismatch, malformed or
oversized metadata, stale/replayed sources, disconnects, finite deadlines,
ordered image chunks, complete checksums, and private capture output. The host C
suite also runs the production inspection codec's independent wire vectors,
limits, and corruption cases. Actual USB/task/copy/backpressure behavior needs
the [physical inspection trials](../docs/usb-inspection.md).

Installer tests run the production orchestrator with real bundles and shared
flash/serial/clock boundaries. The actual USB client decodes the fictional
device's replies. Scenarios cover target selection, protected current/prior data
regions, both running OTA slots, boot-selection changes, incompatible
formats/bootloaders, interrupted transfer, failed verification, and wrong/frozen
startup confirmation. No test scans or accesses physical devices. See the
[installer](../docs/firmware-installation.md) for opt-in hardware validation.

Recovery-kit tests also consume the separately built
`tests/firmware/recovery_fixture` project. Build it with the pinned SDK before
running the Python suite; set `MONITOR_TEST_RECOVERY_BUILD` to an absolute path
when using a non-default build directory. Tests verify real fault-image
integrity and isolation from normal release bundles, SDK/size compatibility,
tamper rejection, and preservation through interrupted-write recovery with the
shared flash/serial fake. Nothing flashes the fixture automatically. Follow the
[recovery procedure](../docs/firmware-recovery.md) only during the explicitly
authorized USB visit; all physical cases remain separate from these tests.

Settings tests reuse the pinned SDK's JSON/TLS sources, with NVS and entropy
fakes. Set `IDF_PATH` (or CMake `MONITOR_IDF_PATH`) to that SDK and use its
Python environment for ephemeral fictional fixture generation. They cover
validation, protected records, failed saves, explicit re-pairing, and bounded
uploads. Tool tests cover the real USB setup client and private owner-file
lifecycle. The [setup guide](../docs/device-setup.md) describes opt-in physical
verification.

Wi-Fi tests run the production event/deadline controller at the native station
boundary. Preview coverage checks that network feedback preserves the image and
source freshness. The opt-in `tests/hardware/wifi_connection.py` trial uses
private credentials to verify correction, controlled station loss/recovery, and
cold startup while capture/display advance. See
[Wi-Fi evidence](../docs/wifi-connection.md).

Shared inspection tests exercise production snapshot ownership, deadlines,
cross-transport conflicts, and HTTP authorization at camera/clock/HTTP
boundaries. Network client tests use real localhost TLS and HTTP with ephemeral
fictional certificates. They test certificate/hostname/time rejection, logical
identity, build/profile matching, complete HTTP/image framing, and reconnects.
The opt-in `tests/hardware/wifi_inspection.py` separately checks the actual
paired monitor; see [HTTPS inspection](../docs/wifi-inspection.md).

Add tests alongside the first behavior they protect. Use host tests for portable
interpretation/model logic, external-boundary fakes for hardware and transport,
and local broker/Home Assistant scenarios for interoperability when needed.
Firmware-specific test projects may live beside the components they exercise;
document their commands here when introduced.

Calibration tests execute the production schema, camera controls, queued
application, source-generation confirmation, and NVS save/reload with the same
pinned SDK JSON library and sensor boundary used by capture tests. Display tests
exercise actual contextual crops, reflected quadrilateral segment outlines, view
changes, and DMA/freshness behavior. Calibration cases also cover unknown
segments, invalid/overlapping polygons, full 21-segment persistence, and reload.
HTTPS boundary tests check authorization and complete payload delivery before
mutation. Windows client tests use real localhost TLS and shared fictional peers
for manual controls, profile polling, saved readback, and lost replies without
repeated writes. No normal test loads owner files or contacts the monitor; see
[calibration](../docs/calibration.md).

The browser editor's production draft/coordinate module is tested with Node 24:
`npm run test:editor`. These tests cover native/USB-down transforms, all regions
and 21 segment slots, invalid/overlapping polygons, unknown geometry,
translation, refresh preservation, context changes, and Apply/Save state. They
run on Windows and Linux in CI. Python tests run the production loopback helper
and verified TLS client with the shared fictional panel peer, covering snapshot
context, revisions, interruption/readback, private files, and browser-origin
access. Windows browser trials use that fictional peer separately from actual
optical acceptance; see the [editor guide](../docs/calibration-editor.md).

For the browser scaling regression, start `python tests/editor/serve_fixture.py`
in the pinned SDK Python environment and open its printed URL with an installed
Playwright CLI browser session. Run
`playwright-cli run-code --filename=tests/editor/scaling.browser.js`, then close
the session and stop the fixture with Ctrl+C. This uses the production editor
and shared fictional TLS panel, never owner files or household hardware. It
checks composited screenshot pixels at Fit, 2×, and 3×, including fractional Fit
enlargement/reduction, plus pointer movement, Undo, and preservation of unsaved
geometry and the original snapshot. Canvas-only pixel tests would miss CSS
interpolation.

The CAD export checks consume actual binary STL files generated by OpenSCAD
2021.01. Export the [mount coupons](../hardware/mount/README.md) first, then run
`python -m unittest discover -s tests/mount -v` with Python 3.12. Only the
standard library is needed. Checks cover closed/oriented solids, connected
pin/handle pieces, tab thickness, the chosen functional pin diameters, the tray
pin pattern, the matching tray/recess cones and seated depth, and the anchor's
under-head tab, outside-edge guides, and face-contact bounds. Carrier checks add
the nominal viewing prism, button height, panel rests, recess, and optical
spacing. Mating-region face slopes check the 45-degree overhang limit in both
print orientations. They were introduced after a real coplanar rounding gap left
exported pins detached despite a sound-looking preview. Missing exports are
unverified inputs, not skipped passes. These checks do not contact a printer,
load private files, or establish physical fit, and they are separate from
firmware CI.

Do not add placeholder passing tests, private panel photographs, real household
identifiers, or automatic live-device access. Keep any future public fixture
corpus independently labeled and fictional or explicitly sanitized, with its
provenance and permitted use documented.
