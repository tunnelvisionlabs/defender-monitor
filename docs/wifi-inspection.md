# Authenticated Wi-Fi inspection

The existing Windows inspection tool now reaches the monitor through native
ESP-IDF HTTPS, using the same framing, build/profile checks, camera controls,
progress, and complete raw snapshots as USB. MQTT and Home Assistant can remain
unconfigured. Explicit [calibration commands](calibration.md) now use the same
paired connection for controls, profile application, alignment, and saving.
Read-only [panel observations](panel-recognition.md) use the same verified
connection and keep current validity separate from historical readings.

## Windows workflow

At the desk, install a trusted bundle, configure Wi-Fi, and provision access
using [offline USB setup](device-setup.md). Pairing creates a new private owner
file; ordinary firmware/network changes preserve it. Existing confirmed pairing
can be reused. To explicitly re-pair, choose a new file:

```powershell
$profile = "xiao-esp32s3-sense-ov3660-round-display"
python tools/setup_monitor.py --port PORT --profile $profile --trust-file local/owner.json pair
python tools/monitor_usb.py --port PORT --profile $profile inspect
```

Wait for `network.state` to be `connected` and `https.state` to be `ready`. The
screen and USB show the current IPv4 address. Then inspect from elsewhere on the
same local network (the address below is fictional):

```powershell
python tools/monitor_usb.py --address 192.0.2.10 --trust-file local/owner.json --profile $profile --bundle artifacts/candidate inspect
python tools/monitor_usb.py --address 192.0.2.10 --trust-file local/owner.json --profile $profile --bundle artifacts/candidate image --output local/captures/panel.png
```

An explicit destination is required for saving; existing PNG/raw/metadata files
are never overwritten. Captures and owner files must resolve inside `local/`, or
another explicitly selected private root. Extracted bundles include both
connections and the pinned Python requirements; no SDK rebuild is required.

After DHCP changes the address, read the new address on the monitor or through
USB and change `--address`. Keep the same owner file. No network scan, mDNS,
router configuration, or re-pairing is necessary. Routing uses a numeric IPv4
address, avoiding an unbounded DNS lookup. The saved certificate DNS name is
verified separately and does not need to resolve.

## Identity and access

The client verifies the saved server certificate, its DNS SAN/hostname, normal
certificate validity times, and exact SHA-256 certificate fingerprint before
sending the bearer token. It then verifies the persistent logical identity and
hardware profile. `--bundle` additionally requires the exact running ELF hash.
Neither an address nor a boot token authenticates the device.

The Windows clock must be correct and the certificate valid. There is no
verification bypass option or trust-on-first-network-use flow. Renew expired or
replaced access through explicit USB pairing. The ESP32 does not require UTC to
authenticate bearer requests; it is not validating a client certificate.
Provisioning-time certificate checks remain as documented in the setup guide.

Missing/pending owner trust, certificate/hostname/time errors, identity/profile/
build mismatches, unauthorized access, and unavailable pairing are explicit
failures. USB reports `unpaired`, `waiting_wifi`, `ready`, and listener errors.
The access token is read from the private owner file, never command arguments,
URLs, diagnostic responses, or logs. USB/flash access and stored-secret limits
remain those described in [setup](device-setup.md).

Re-pairing invalidates the previous revision before the listener restarts.
In-flight sends check that revision between packets; revoked access cannot
finish a new successful transfer. Listener replacement releases the old server
before starting its replacement. Identity, Wi-Fi, broker settings, and
calibration are preserved.

## Versioned protocol and ownership

Inspection uses `POST /api/v1/inspect` with an exact `Authorization: Bearer`
token and `Content-Type: application/octet-stream`. The body is one version-1
COBS/CRC request from the [shared USB protocol](usb-inspection.md), optionally
preceded by a zero delimiter. INFO (1) and IMAGE (2) have empty payloads;
calibration operations 9–14 accept complete bounded requests.
[OTA staging/status/cancel](ota-staging.md) uses operations 15–17, and
[activation](ota-updates.md) uses operation 18. Upload staging uses operation 19
and the separate
[bounded binary upload](ota-staging.md#bounds-and-status-contract) at
`POST /api/v1/ota-upload`, with the same paired access. Remote network
setup/pairing/reconnect mutations are rejected. HTTP errors use 400/401/413/503;
an unpaired device does not start a listener.

A successful response is a chunked HTTP body containing the same response,
ordered image-data, and final CRC frames as USB. The client checks HTTP framing
and media type in addition to protocol framing, image length/order, and CRC.
Trailing, malformed, truncated, expired, or mismatched results cannot be saved.
Every request uses a new verified TLS session; there are no automatic retries.

One fixed 153,600-byte PSRAM snapshot is shared across USB and HTTPS. A camera
owner copies a newly delivered frame and immediately returns its SDK lease.
Another image request receives busy while that copy/transfer is owned. A slow
client holds only the fixed copy, never the camera buffer. Cancellation,
timeouts, and failed writes release it; no image queue grows behind a slow peer.

Images retain boot/acquisition identity, first-DMA source timestamps, delivery
and transfer-start times, RGB565 MSB bytes, and native sensor coordinates. They
are independent of LCD orientation. `request_elapsed_us` is computer-side
elapsed request time, separate from device source time. Network receipt/file
creation does not renew source freshness or constitute a valid RO observation.

## Resource limits and validation

The native server allows one TLS client, two URIs, 512-byte request headers,
64-byte URI and 3105-byte body limits, a five-second handshake timeout, and a
three-second post-handshake header deadline. Body reception checks a two-second
deadline; native socket reads/writes also have two-second waits. The lifecycle
owner enforces a twenty-second total post-handshake session limit at 250 ms
intervals, including slow header senders. It shuts down overdue sockets; the SDK
owner performs TLS/socket cleanup. The separate OTA upload route permits one
accepted application of at most 3 MiB and a 200-second session; ordinary
inspection bounds remain unchanged. Every response closes its session.

Snapshot acquisition allows six seconds and image sending allows eight seconds.
Packets contain at most 1024 image bytes. Windows requests have a twenty-second
deadline and response bounds of one protocol frame for INFO and 170,000 bytes
for IMAGE. These are configured limits, not notification-latency measurements.

TLS allocations, eligible Wi-Fi/LwIP data, and the bounded USB packet/framing
workspace use PSRAM. The USB driver copies through internal rings; DMA buffers
and task stacks remain internal. Radio limits are six static RX, twelve dynamic
RX, two static TX, and eight cached TX buffers, with an aggregation window of
six. Ordinary eligible allocations over 1024 bytes prefer PSRAM. The server
stack is 10,240 bytes; its lifecycle owner uses 4096 bytes. The validation
target is at least 16,384 free internal bytes while capture/preview advance
during transfers.

Native tests exercise the real shared snapshot and HTTP authorization paths at
camera/clock/HTTP boundaries. Python tests use real localhost TLS/HTTP peers and
fictional certificates, including wrong hostname, expired/untrusted
certificates, wrong identity/build, truncated bodies/images, and reconnects. No
routine check loads private settings or accesses hardware.

The opt-in `tests/hardware/wifi_inspection.py` trial records private build,
progress, timing, and memory evidence. It covers USB pairing/readback, revoked
and unauthorized access, interrupted and slow clients, concurrent USB/Wi-Fi
requests, station loss/recovery, and current complete images. Physical desk and
Defender results are recorded separately for the tested candidate.

## Physical evidence

The November 10, 2026 candidate was built with ESP-IDF 5.5.5 for the XIAO
ESP32S3 Sense, stock OV3660, and Round Display, with the supplied antenna
attached and USB pointing down. Both display switches remained off, and both
microSD slots were empty. Windows used the SDK's Python 3.12.14, pyserial 3.5,
and cryptography 44.0.3. The tested ELF SHA-256 was
`81b75f741c8160d8c467cb132a765f0bb62bb8df141698591b3b1b435062d09f`. The firmware
compiled, all 100 native scenarios and 92 Python tooling tests passed, and
formatting passed. Windows Application Control initially blocked the rebuilt
Wi-Fi test program; ordinary rebuild/retry allowed the complete suite to execute
without security-policy changes.

The desk trial passed authenticated inspection, complete snapshots, unauthorized
request rejection, partial-transfer recovery, slow-header cleanup, a conflicting
USB image request, station disconnect/reconnect, and explicit USB re-pairing.
The previous owner access stopped working, while logical identity, Wi-Fi, and
unset broker settings were preserved. Capture and preview advanced throughout
the recorded checks. Five repeated snapshots took 2.015-2.266 seconds each,
including TLS setup; the observed internal-memory minimum was 17,668 bytes.

After moving to independent USB power beside the Defender, a new boot session
reloaded saved Wi-Fi and pairing without USB service or MQTT. The Windows
computer obtained five complete images remotely, with the expected build,
profile, identity, controls, native coordinates, source timing, and CRC. Capture
and preview counters each advanced by 114 during the sample. Requests took
1.922-2.297 seconds, and the internal-memory minimum was 19,340 bytes.
Unauthorized access and an interrupted transfer were also rejected/recovered at
that location. The extracted bundle's `inspect` and `image` commands passed.

The monitor was held without a carrier, so the images were close, off-center,
and overexposed. This trial establishes remote transport, not usable panel
framing, calibration, recognition, shroud performance, or local optical
readability. The owner confirmed a connected monitor beside the panel; the USB
supply's output rating remains unknown. Memory minima are observed samples, not
worst-case reserves for future calibration, recognition, MQTT, or OTA.
Credentials, addresses, identities, raw status, and captures remain in ignored
`local/` storage.
