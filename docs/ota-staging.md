# Authenticated OTA staging

`stage_firmware.py` sends an owner-selected application to the monitor's
inactive OTA slot. The running image, boot selection, calibration, connection
settings, pairing, and identity remain unchanged. The firmware verifies the
transfer and flash readback before reporting `staged`.
[Activation, local health, and rollback](ota-updates.md) are separate explicit
operations; staging alone never restarts the monitor.

The default workflow uploads the application over the monitor's existing paired
HTTPS endpoint. The Windows sender opens no listener, creates no source
certificate/key, and needs no inbound firewall exception or administrator
approval. Upload firmware is required on the monitor; see bootstrap below.

Legacy pull bench trials on the OV3660 Sense/Round Display assembly passed
authenticated staging, corrupted-image rejection, interrupted transfer,
cancellation, and saved-calibration retention. Older pre-OTA installations
require the USB bootstrap described in [activation](ota-updates.md). Final
shroud, MQTT/Home Assistant workload, and electrical/thermal margins remain
separate acceptance work. A physical upload/activation trial passed from the
owner's current, unelevated Windows account with the Public firewall enabled,
zero explicit sender inbound allowances, and no sender socket bind. The exact
candidate booted and confirmed fresh capture/display, unchanged saved
calibration, and retained camera controls. A separate standard-account login was
not used for this trial.

## Windows workflow

Use Python 3.12 with the [bundle's pinned requirements](firmware-bundles.md).
The bundle includes `stage_firmware.py`, `monitor_network.py`, and the shared
client. Keep the existing confirmed owner trust file from
[USB setup](device-setup.md). Wi-Fi and paired HTTPS must be working. MQTT and
Home Assistant are not needed.

Use an ordinary, unelevated terminal. Only outbound HTTPS to the selected
monitor is needed; leave the Windows firewall enabled and its inbound rules
unchanged.

The addresses below are fictional:

```powershell
$profile = "xiao-esp32s3-sense-ov3660-round-display"
$connection = @("--address", "192.0.2.10", "--trust-file", "local/owner.json", "--profile", $profile)
python tools/stage_firmware.py @connection status
python tools/stage_firmware.py @connection stage --bundle artifacts/candidate
```

From an extracted bundle, omit `tools/`. The helper validates the bundle and
snapshots the exact application bytes before any device request. It reports the
current/candidate ELF identities and bytes sent, then waits for authenticated
device verification. Bytes sent are not proof of flash writes or readiness. Keep
it running during the transfer. `staged` means the verified candidate is
available; the running firmware keeps operating and no restart is requested.

Ctrl+C during upload closes the stream; a truncated stream cannot stage. The
server serializes HTTPS requests, so another status/cancel command waits until
that stream releases its session. Inspect afterward; a lost final reply can
follow a completed stage. To cancel a queued or completed stage explicitly:

```powershell
python tools/stage_firmware.py @connection cancel
python tools/stage_firmware.py @connection status
```

Cancellation first reports `cancelling`; the worker closes its transport and
aborts any live write before reporting `cancelled`. It is observed between
bounded native calls. Cancelling a completed stage invalidates that session's
readiness without changing boot selection. Cancellation does not establish which
state an interrupted operator request reached.

If a reply is lost, the helper does not repeat the mutation or claim success.
Read `status` before deciding on another operation. A new boot or different
request/build stays unconfirmed. A partial image is never selected for boot.
Staging state is volatile: after restart it returns to `idle`, and an old
inactive image has no accepted staging session. Re-stage it explicitly if
needed.

## One-time bootstrap and legacy pull

Older firmware does not advertise upload support. The default command stops
before mutation and explains the bootstrap; it never starts a sender listener or
changes firewall policy automatically. Install an upload-capable bundle once by
USB, or explicitly use the existing pull workflow:

```powershell
python tools/update_firmware.py @connection update --bundle artifacts/upload-capable --serve-address 192.0.2.20 --serve-port 8443 --receipt local/bootstrap-01.json
```

This legacy exception needs a monitor-reachable Windows source address and
inbound firewall access, which may require administrator approval. It is not the
standard-user upload workflow. After bootstrap, omit both `--serve-*` options.
`--serve-port` alone is rejected. Legacy transfer/status/cancellation remain
supported for older installations.

## Trust and compatibility

Both workflows verify the saved monitor certificate, hostname, logical identity,
and hardware profile before sending credentials or authorizing an update. Upload
metadata binds the candidate to the current boot, generation, request ID, and
pairing revision. One authenticated stream may claim that exact image length;
replay/resume and a second upload are rejected. The owner-selected bundle still
requires a trusted origin; hashes establish integrity, not a vendor release
signature or Secure Boot.

### Legacy source trust

The existing owner file verifies the monitor's certificate, hostname, logical
identity, and profile before credentials or update requests are sent. That
authenticated channel authorizes one temporary source certificate, a random
source bearer, and the candidate metadata for the selected boot/generation. The
Windows source has a fresh P-256 key and a certificate valid for one hour. Its
`update-<request-id>.local` DNS SAN is verified independently of the numeric
routing address; no DNS entry is required.

Native ESP-IDF HTTPS retains certificate-chain, name, and validity checks. The
build requires certificate-date checking and rejects insecure TLS settings;
older generated configurations need the fresh configuration from the
[development guide](development.md#firmware-toolchain). The authenticated
request supplies UTC seconds for those validity checks; the Windows clock must
be correct. Acquisition age continues using monotonic time. No certificate
bypass or permanent update credential is provisioned. The source permits one
authenticated image GET, with no redirects, file browser, or arbitrary path
access. Handshake/request socket timeouts are four seconds. Authenticated body
writes allow a twenty-second receiver pause, capped by the remaining 180-second
source deadline, so flash work does not inherit the short handshake timeout. Its
private key files live in a temporary directory under ignored `local/` and are
removed during normal cleanup. Windows directory ACLs remain the owner's
responsibility, as in setup.

### Shared image verification

The device checks hardware/layout/storage ABI compatibility, the live partition
table digest, exact installed bootloader bytes, available OTA capacity, and a
confirmed/initial running boot selection. Storage ABI compatibility is a release
contract; this workflow performs no schema migration. An unconfirmed running
image cannot overwrite its fallback. The downloaded application descriptor must
match project, version, SDK, and intended ELF digest. Complete file SHA-256,
native image validation, flash readback, and the unique embedded release
contract must all agree before readiness. Image writes stay in the inactive
application partition. ESP-IDF also clears that slot's old inactive boot record
when reusing it; the running image's active boot record and effective selection
remain unchanged. The raw OTA-metadata digest can therefore change during
staging. Transfer/activation guards bind the active SDK-selected record rather
than rejecting this expected inactive-record cleanup.

## Bounds and status contract

HTTPS uses the existing `/api/v1/inspect` framing: operations 15 (status), 16
(legacy pull stage), 17 (cancel), 18 ([activate](ota-updates.md)), and 19
(upload stage). USB does not expose these OTA operations. Control bodies are
bounded to 3,072 bytes, with bounded JSON nesting/nodes and exact field sets.
Stage/cancel bind logical identity, boot ID, and the last observed generation.
An identical repeated stage request returns its existing state; reusing its ID
with changed input or replaying an earlier generation cannot start another
write. Pairing revocation aborts outstanding work between native calls.

Upload stage omits the pull URL/certificate/bearer/UTC fields. The sender then
posts the raw application to `POST /api/v1/ota-upload`, using the same owner
bearer and `Content-Type: application/octet-stream`, `X-OTA-Request` (the exact
32-character request ID), and the accepted `Content-Length`. A bounded JSON
status response confirms staging only after verification. TLS, pairing, length,
and active request checks precede body intake. No activation is implicit.

There is one worker, one queued/active stage, a 4 KiB transfer buffer, one extra
4 KiB PSRAM upload mailbox, and a 6,144-byte worker stack target. The HTTPS
owner copies bounded chunks into that mailbox and yields under backpressure;
only the OTA worker owns flash, digest, and readback operations. The application
limit is 3 MiB per slot. Transfer and verification have a 180-second monotonic
budget. An upload HTTPS session is capped at 200 seconds, with the existing
two-second native socket wait. The Windows uploader uses a five-second verified
connect, twenty-second idle operations, and a 200-second overall deadline.

For legacy pulls, source certificates are limited to 1,200 bytes and network
reads use a four-second native timeout. A temporary no-data timeout continues
reading the same stream after checking cancellation, ownership, and the total
deadline; connection errors and incomplete EOF remain failures. The helper
allows 200 seconds of polling and keeps its image source open across temporary
status-read connection failures. Trust, identity, and malformed-response
failures stop it; an unavailable read never establishes success. No new
transfer, resume, or redirect is automatic. SDK/TLS allocations are additional
costs; these bounds are not measured hardware memory margins.

With camera, display, paired HTTPS, and OTA active in the legacy-pull assembled
trials, the smallest reported internal free heap was 17,304 bytes against a
16,384-byte acceptance target. The smallest observed OTA-worker stack margin was
2,300 bytes. These measurements cover the tested workload with MQTT
unconfigured.

Status distinguishes `idle`, `queued`, `connecting`, `downloading`, `verifying`,
`staged`, `cancelling`, `cancelled`, `failed`, and initialization
unavailability. It reports request/generation, current/candidate ELF hashes,
written/expected bytes, target offset, a redacted error, and worker stack
headroom. Source routes, certificates, and tokens are not returned. The local
display shows OTA state, percentage, and `current>candidate` ELF prefixes, or a
short failure reason. It alternates with network state/address every two seconds
so the service address remains accessible. This feedback does not renew camera
freshness. Flash work can interrupt acquisition: reported camera-source age
reached 27.1 seconds during the assembled trials. Allow for capture gaps during
updates; unchanged cached pixels do not become fresh evidence.

## Automated verification

Native tests execute the production schema/controller, real SDK JSON/SHA code,
real SDK-generated app images, and simulated network/flash boundaries. They
cover both slots, protected-region retention, target/selection changes,
unconfirmed running images, duplicates, cancellation, pairing revocation,
interruption, digest/readback/contract rejection, and deadlines. HTTP-boundary
tests reject unauthenticated and incomplete requests before queueing work.

Windows tooling tests use real local TLS peers and the real temporary source
with fictional identities, plus actual firmware bundles. They exercise
certificate/name rejection, bearer/path restrictions, complete staging, lost
replies, changed boots, and source failures. They do not establish native radio,
flash timing, camera responsiveness, or memory/stack margins on hardware.

Native API references:
[ESP-IDF HTTPS streaming](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32s3/api-reference/protocols/esp_http_client.html#http-stream)
and
[application OTA validation](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32s3/api-reference/system/ota.html).
