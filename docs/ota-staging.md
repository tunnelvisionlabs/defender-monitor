# Authenticated OTA staging

`stage_firmware.py` sends an owner-selected application to the monitor's
inactive OTA slot. The running image, boot selection, calibration, connection
settings, pairing, and identity remain unchanged. The firmware verifies the
transfer and flash readback before reporting `staged`.
[Activation, local health, and rollback](ota-updates.md) are separate explicit
operations; staging alone never restarts the monitor.

Bench trials on the OV3660 Sense/Round Display assembly passed authenticated
staging, corrupted-image rejection, interrupted transfer, cancellation, and
saved-calibration retention. Older pre-OTA installations require the USB
bootstrap described in [activation](ota-updates.md). Final shroud, MQTT/Home
Assistant workload, and electrical/thermal margins remain separate acceptance
work.

## Windows workflow

Use Python 3.12 with the [bundle's pinned requirements](firmware-bundles.md).
The bundle includes `stage_firmware.py`, `monitor_network.py`, and the shared
client. Keep the existing confirmed owner trust file from
[USB setup](device-setup.md). Wi-Fi and paired HTTPS must be working. MQTT and
Home Assistant are not needed.

The monitor pulls the image from a temporary HTTPS server on the computer. Pick
the computer's local IPv4 address that the monitor can reach. Windows firewall
access for that listener is required; there is no automatic firewall change or
network discovery. Use an explicit `--serve-port` if a fixed firewall rule needs
one; zero chooses an available port.

For Windows application rules, check the running Python interpreter as well as
its virtual-environment launcher, any existing explicit inbound block, and
whether the selected port is already occupied. These can prevent the monitor
from reaching the source even when outbound inspection works.

The addresses below are fictional:

```powershell
$profile = "xiao-esp32s3-sense-ov3660-round-display"
$connection = @("--address", "192.0.2.10", "--trust-file", "local/owner.json", "--profile", $profile)
python tools/stage_firmware.py @connection status
python tools/stage_firmware.py @connection stage --bundle artifacts/candidate --serve-address 192.0.2.20 --serve-port 8443
```

From an extracted bundle, omit `tools/`. The helper validates the bundle and
snapshots the exact application bytes before any device request. It reports the
current/candidate ELF identities and transfer progress, then reads authenticated
status until staging succeeds or fails. Keep it running during the transfer.
`staged` means the verified candidate is available; the running firmware keeps
operating and no restart is requested.

For explicit cancellation, use another terminal with the same selected target:

```powershell
python tools/stage_firmware.py @connection cancel
python tools/stage_firmware.py @connection status
```

Cancellation first reports `cancelling`; the worker closes its transport and
aborts any live write before reporting `cancelled`. It is observed between
bounded native calls. Cancelling a completed stage invalidates that session's
readiness without changing boot selection. Ctrl+C closes the helper's image
source; it does not establish which state the monitor reached.

If a reply is lost, the helper does not repeat the mutation or claim success.
Read `status` before deciding on another operation. A new boot or different
request/build stays unconfirmed. A partial image is never selected for boot.
Staging state is volatile: after restart it returns to `idle`, and an old
inactive image has no accepted staging session. Re-stage it explicitly if
needed.

## Trust and compatibility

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

Trust is in the owner-selected source and artifact. Bundle hashes establish
integrity; this workflow does not authenticate a vendor release signature or
enable Secure Boot. Obtain the bundle from a trusted build.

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
(stage), 17 (cancel), and 18 ([activate](ota-updates.md)). USB does not expose
these OTA operations. Bodies are bounded to 3,072 bytes, with bounded JSON
nesting/nodes and exact field sets. Stage/cancel bind logical identity, boot ID,
and the last observed generation. An identical repeated stage request returns
its existing state; reusing its ID with changed input or replaying an earlier
generation cannot start another write. Pairing revocation aborts outstanding
work between native calls.

There is one worker, one queued/active stage, a 4 KiB transfer buffer, and a
6,144-byte worker stack target. The application limit is 3 MiB per slot; source
certificates are limited to 1,200 bytes. Transfer and verification have a
180-second monotonic budget, checked between native calls; network I/O uses a
four-second native timeout. A temporary no-data timeout continues reading the
same stream after checking cancellation, ownership, and the total deadline;
connection errors and incomplete EOF remain failures. The helper allows 200
seconds of polling and keeps its image source open across temporary status-read
connection failures. Trust, identity, and malformed-response failures stop it;
an unavailable read never establishes success. No new transfer, resume, or
redirect is automatic. SDK/TLS allocations are additional costs; these bounds
are not measured hardware memory margins.

With camera, display, paired HTTPS, and OTA active in the assembled trials, the
smallest reported internal free heap was 17,304 bytes against a 16,384-byte
acceptance target. The smallest observed OTA-worker stack margin was 2,300
bytes. These measurements cover the tested workload with MQTT unconfigured.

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
