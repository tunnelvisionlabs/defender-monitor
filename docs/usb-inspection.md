# Local USB inspection

The Windows-compatible Python tool inspects the selected running build, camera
controls, acquisition progress, and preview progress without Wi-Fi. It can also
request one complete native camera image. It does not flash, reset, calibrate,
configure connections, or create a persistent identity.

The read-only `observation` command returns current PF/OFF validity and
separately historical results. See [recognition](panel-recognition.md) for
freshness, calibration requirements, and the independently labeled trial.

The same tool and response validation also support
[authenticated HTTPS](wifi-inspection.md). Both transports share one fixed
snapshot; conflicting image requests receive busy. Offline USB setup remains
available independently of the network listener.

## Owner workflow

Use Python 3.12 and the pinned requirements in an isolated environment, or the
existing pinned SDK Python environment. The
[firmware bundle](firmware-bundles.md) includes `monitor_usb.py` and its
requirements; no local firmware build is needed.

From the repository root, substitute the explicitly selected device port:

```powershell
python -m pip install -r tools/requirements.txt
$profile = "xiao-esp32s3-sense-ov3660-round-display"
python tools/monitor_usb.py --port PORT --profile $profile inspect
python tools/monitor_usb.py --port PORT --profile $profile observation
python tools/monitor_usb.py --port PORT --profile $profile image --output local/captures/panel.png
```

From an extracted bundle, use `python monitor_usb.py` instead. Add `--bundle`
before the command to require its exact running ELF identity:

```powershell
python monitor_usb.py --port PORT --profile $profile --bundle . inspect
```

Port and profile are required; no device is selected automatically. A mismatched
profile/build is rejected before requesting an image. The profile describes the
firmware configuration, not independent proof of the full assembly. USB opens
with DTR/RTS initially deasserted and requests no reset. Close other serial
monitors first.

`inspect` returns JSON: full ELF digest, release/layout/storage contract, actual
running partition, chip/memory facts, boot-scoped correlation token, acquisition
counters, last source timestamp/age/error, cached camera controls, and preview
progress. Historical counters do not imply fresh monitoring. Missing settings
are explicitly invalid. Exposure/gain control values are driver codes, not
measured time or effective gain; automatic sensor control may change those
independently.

An image request checks the peer, then copies the next valid delivered
acquisition into one dedicated buffer. It saves a PNG, exact native MSB-first
RGB565 bytes in a `.rgb565` sidecar, and provenance in a `.json` sidecar, all
using the selected output stem. PNG conversion preserves the full image and
native sensor axes; it does not apply the Round Display's X reflection.
Calibration coordinates refer to native pixels. Metadata keeps source/delivery
timestamps, boot token, sequence, and build; transfer completion never renews
age.

Snapshots also carry the source's camera-control generation. The client rejects
a mismatch with request-time inspection rather than attributing old pixels to
new settings. Calibration status and explicit mutations use the separate
[calibration workflow](calibration.md); ordinary `inspect`/`image` stay
read-only.

Only completely transferred, checksum-verified images are saved. Existing files
are never replaced. Metadata is written last; handled write errors remove files
created by that save, while abrupt process/power loss may leave partial output.
Choose a new name for a retry. Store captures and raw inspection under ignored
`local/`; they may reveal installation details. Images are never saved
implicitly.

## Protocol version 1

The native USB Serial/JTAG connection carries bounded binary frames. Routine ESP
logs are separate `LOG` records, not response payloads. Raw boot/panic output
may precede or interrupt protocol output; bounded framing/CRC checks reject it.
A text-only terminal no longer provides normal application diagnostics; use
`inspect` instead.

Inspection also reports the SDK-selected boot offset, running OTA image state,
and a stable OTA-data digest. The installer checks these against ROM reads to
avoid overwriting an unconfirmed image or a changed boot selection. These are
boot metadata observations, not an implemented OTA activation/health workflow.

Setup operations 3–7 add redacted settings status, explicit identity creation,
upload begin, ordered upload chunks, and commit. Begin carries a one-byte record
kind (Wi-Fi 1, broker 2, pairing 3), little-endian 32-bit length, and CRC-32.
Chunks carry a little-endian 32-bit offset followed by at most 1024 data bytes.
Commit has no payload and returns accepted/saved/applied JSON. Status and
identity requests have no payload. See [offline setup](device-setup.md) for
records, bounds, failure handling, and the authentication/trust contract.

Operation 8 has no payload and requests a station reconnect without changing
saved settings. Its empty response acknowledges the request; inspect the
[network lifecycle](wifi-connection.md) for actual recovery.

Operations 9–14 are calibration status, camera control, profile apply, alignment
view, explicit save, and saved-profile readback. They share the camera-owner
queue and validation used by authenticated HTTPS. Mutating requests are complete
JSON payloads bound to the current boot/revision; no partial profile can apply.
See the [calibration contract](calibration.md) for bounds and uncertain
outcomes.

Operation 20 has no payload and returns the bounded recognition observation
snapshot without acquiring an image, renewing source age, or mutating settings.
It remains available during OTA startup confirmation. INFO advertises
recognition protocol 1; older firmware does not support this command.

Each packet is COBS-encoded and terminated by zero. Decoded fields are:

| Bytes     | Meaning                                         |
| --------- | ----------------------------------------------- |
| 0–3       | ASCII `DM17`                                    |
| 4–7       | Version (1), kind, operation, and status        |
| 8–11      | Unsigned little-endian request ID               |
| 12–13     | Unsigned little-endian payload length           |
| 14 onward | Payload, then IEEE CRC-32 of header and payload |

Payloads are at most 3,072 bytes; the wire buffer is 3,104 bytes. Kinds are
request (1), response (2), image data (3), image end (4), and log (5).
Inspection (1) and image (2) requests have a nonzero ID, zero status, and empty
payload; setup/calibration operations use their bounded payloads above. Protocol
status is success (0), bad request (1), busy (2), not ready (3), or timeout (4).
Malformed/unsupported-version frames are discarded; a valid but unsupported
request receives bad request. A leading zero resynchronizes an interrupted
command. Device replies also start with a delimiter so the first response can be
separated from raw startup text. A partial device request expires after one
second without input. Requests are handled serially; only the fixed 1,024-byte
SDK RX buffer awaits later work, with no unbounded command queue.

Inspection responses and initial image metadata are bounded UTF-8 JSON. Image
data has a four-byte little-endian offset and at most 1,024 data bytes. Offsets
must be contiguous and total 153,600 bytes (320 × 240 × 2). The end packet
contains the whole-image IEEE CRC-32. Response/data/end packets echo the request
ID and operation; logs use zero for both. The client rejects conflicting
operations, incompatible shape/build/provenance, missing/duplicated chunks,
stale source age, replayed acquisitions, and a changed boot session.

The device waits at most six seconds for an image and bounds transfer work to
eight seconds, with a 200 ms packet enqueue deadline and 20 ms SDK write waits.
SDK writes are at most 256 bytes because each supplied span is enqueued
atomically into a 1,024-byte TX ring. The client allows 15 seconds per request,
with short serial read/write timeouts. These are implementation limits, not a
Home Assistant latency guarantee. A stalled transfer is abandoned; reopen and
retry with a fresh request. There is no automatic replay/resume or reset.

Capture publishes a bounded copy only for a pending request. One 153,600-byte
PSRAM snapshot is reused after transmission/abandonment; USB never owns the SDK
camera lease. A cancelled copy must finish before reuse. Status uses short
critical sections. Encoding/writes use a separate task and fixed buffers. Four
bounded log records can wait; diagnostics are truncated/dropped under
backpressure so they cannot stop capture or preview. One USB writer emits
frames.

## Physical access

This is an unauthenticated physical USB inspection interface. Framing provides
integrity, not secrecy or authenticated owner identity. Anyone with port access
can request an image. [Offline setup](device-setup.md) now handles credential
entry and pairing through the same versioned framing, with private input and
redacted responses. [Calibration commands](calibration.md) also use this
connection. Boot tokens are not credentials or stable identity; stored-secret
protection is described in setup.

## Verification

Python tests exercise the production client/codec at a shared fragmented serial
boundary. Native C tests exercise the production firmware codec with an
independent wire/CRC vector, maximum payloads, zero runs, truncation,
corruption, and capacity failures. Camera tests cover cached controls without
acquisition or mutation. These alone do not establish physical USB behavior.

Physical acceptance records exact build/hardware, identity inspection, image
transfer, malformed/oversized request recovery, slow/disconnected computer
behavior while capture/preview continue, and actual unplug/reconnect. Raw
evidence belongs in ignored local storage.

Run the opt-in hardware trials only against an explicitly selected installed
build. They request private camera captures and simulate malformed/slow/closed
serial peers; they never flash or reset the monitor:

```powershell
python tests/hardware/usb_inspection.py --port PORT --profile $profile --bundle artifacts/defender-monitor --evidence local/validation/inspection-trial
```

On 2026-11-10, Windows/Python 3.12.14/pyserial 3.5 trials on the recorded
XIAO/OV3660/Round Display assembly confirmed the selected running ELF
`d8a8721dac1cd797bcc3fd567bacb00a0a695b84a1f18b33f7616dfd15ef014e`. The
application image is 363,872 bytes. Three complete images took 1.781 s including
private file export, while capture and preview each advanced nine frames.
Malformed/oversized/truncated input recovered. During a 3.109 s slow reader
trial, capture and preview each advanced 17 frames; only 15,180 host bytes were
queued, and a subsequent complete capture passed. Closing/reopening serial
during image transfer also recovered without a device restart. Final reported
free memory was 153,211 internal bytes and 7,907,908 PSRAM bytes. These are
bench USB measurements, not panel-recognition or deployment acceptance.

After the owner unplugged USB for at least five seconds and reconnected it,
inspection confirmed a new boot token and the same expected build. Across a
subsequent observation interval, capture advanced five frames and preview four;
a complete 153,600-byte image and the packaged inspection command both passed.
The continuous USB edge watcher had expired before the owner's action, so the
physical interruption is owner-confirmed and restart evidence is the saved
before/after boot identity plus current progress, rather than a captured port
disconnect event.

The local Windows cached compiler path crashed in the SDK RGB driver;
compilation with `CCACHE_DISABLE=1` succeeded without changing the pinned SDK or
its sources. This workaround is recorded in the parent implementation plan. The
independent C camera/inspection checks pass locally. Normal rebuilds and retries
during Wi-Fi work also allowed current preview/settings/Wi-Fi host suites to
execute successfully without Windows policy changes.
