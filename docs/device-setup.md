# Offline USB setup

The Windows setup tool saves Wi-Fi, optional broker settings, and inspection
pairing without rebuilding firmware or needing a network. Saving alone does not
establish connection: [Wi-Fi](wifi-connection.md) separately applies confirmed
settings and reports its outcome. [Authenticated inspection](wifi-inspection.md)
starts separately once Wi-Fi and saved pairing are ready. Capture and local
preview continue during setup.

Use Python 3.12 and the pinned `tools/requirements.txt`, also included in
bundles. Select the actual port/profile explicitly. Inspection checks the
responding profile before mutation. Physical USB is a trusted service interface.

```powershell
$profile = "xiao-esp32s3-sense-ov3660-round-display"
python tools/setup_monitor.py --port PORT --profile $profile status
python tools/setup_monitor.py --port PORT --profile $profile wifi
python tools/setup_monitor.py --port PORT --profile $profile --trust-file local/owner-trust.json pair
```

`wifi` prompts for the network name and password without echoing either. Secrets
never appear in command arguments. First explicit setup creates logical
identity; `identity` can do this separately. Later calls preserve identity.
`status` is read-only and reports public identity, revisions, configured flags,
errors, and certificate metadata. It returns no network names, broker endpoints,
passwords, private keys, access tokens, or hashes of password-bearing records.

Alternatively, supply a UTF-8 JSON file in ignored `local/` storage using
`--settings-file`. A fictional Wi-Fi example is:

```json
{ "ssid": "FictionalLab", "password": "fictional-password" }
```

The baseline is 2.4 GHz WPA2/WPA3 Personal. SSIDs are 1–32 bytes; passwords are
8–63 printable ASCII bytes or 64 lowercase hexadecimal PSK characters. Open and
enterprise networks are unsupported. JSON `null` unconfigures Wi-Fi. Wi-Fi-only
setup with MQTT unconfigured is valid and is the first calibration setup.

Broker setup requires an explicit private file; there is no inferred household
broker, default credential, or Home Assistant API token:

```powershell
python tools/setup_monitor.py --port PORT --profile $profile --settings-file local/broker.json broker
```

All six fields are required: `host` (ASCII DNS name or IPv4, at most 253 bytes),
`port` (1–65535), `transport` (`tls` or explicitly `plain`), `username` (at most
128 bytes), `password` (at most 256 bytes), and `ca` (PEM CA trust, at most 4096
bytes). TLS requires parseable CA certificates; the eventual client must verify
the hostname/certificate. Plain transport requires empty `ca` and supplies no
encryption. Empty username/password support brokers without client credentials.
JSON `null` explicitly leaves MQTT unconfigured. Broker connection and IPv6
endpoint support are separate from this initial settings implementation.

## Inspection access and trust

`pair` explicitly creates or replaces inspection access. Choose a new owner file
each time; existing files are never overwritten. Re-pairing preserves identity
and calibration. Ordinary Wi-Fi/broker changes preserve pairing.

The shared contract for authenticated inspection is HTTPS with a per-device
P-256 server key/certificate and an independent random 256-bit bearer token. The
self-signed certificate has DNS SAN `defender-<logical_id>.local`. The owner
file binds that expected name, the exact public certificate and SHA-256 DER
fingerprint, logical identity, supported profile, and private access token. It
contains no server private key. The private key is sent over USB and saved on
the device.

The inspection client verifies TLS against this saved certificate and DNS name,
including normal time checks, while using an explicitly selected routing
address. An address or Wi-Fi connection alone is not authentication. The
`.local` certificate name does not imply mDNS exists. No shared firmware key,
cloud, household CA, or HA token is required. Certificates expire after ten
years; renew using explicit offline re-pairing. Provisioning checks key
correspondence, trust, and DNS identity. It allows certificate time flags
because device wall time is not established during offline setup.

The owner file is written as `pending` before sending access material. It
becomes `confirmed` only after a saved revision and matching public
identity/fingerprint readback. A lost reply/save failure retains the pending
file. After restarting, compare `status` with its identity, server name, and
fingerprint before retrying or re-pairing. Confirmation proves USB provisioning;
HTTPS readiness and an authenticated request establish network inspection.

Keep owner files/settings in ignored `local/`. `--private-root` selects another
explicit private directory, including in an extracted bundle. File arguments
must resolve inside that root. Exclusive creation uses restrictive POSIX file
permissions where supported; Windows directory ACLs remain the owner's
responsibility. USB traffic and NVS secrets are unencrypted. Physical USB/flash
access can read or replace credentials. Flash encryption, secure boot, and
irreversible fuse changes are not enabled.

## Persistence and failures

Identity is a versioned random 128-bit logical ID in `monitor_id`. Wi-Fi,
broker, and pairing are independent version-1 NVS blobs in `monitor_cfg`. Each
complete record contains `version`, `revision`, and `value`. Calibration is
never opened. Updates compare expected revision, commit through native NVS, and
read back exact bytes. Ordinary replacement updates one record only. Storage ABI
remains 1.

Results distinguish `accepted`, `saved`, and `applied`. Invalid fields,
duplicates, unsupported versions, bounds violations, invalid certificates/keys,
and stale revisions cannot write. Successful commit/readback establishes saved;
applied remains false until a real consumer applies the record. Failed writes or
commits are unconfirmed and block further writes to that record until restart
and readback resolve the outcome. The last confirmed in-memory record remains.
Power-loss recovery can leave the old or new complete record; a missing response
does not identify which. See the
[SDK NVS guarantees](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32s3/api-reference/storage/nvs_flash.html).

Initialization errors never trigger an application erase fallback. Missing
identity needs explicit setup; corrupt/unsupported identity cannot silently
become a different device. Invalid saved settings remain errors. Incompatible
schemas require a deliberate migration/service decision.

USB uploads have one fixed 8192-byte buffer, a 30-second total deadline, ordered
chunks of at most 1024 bytes, exact length, and CRC-32. Incomplete, expired,
corrupt, or out-of-order uploads cannot save. A new begin replaces an incomplete
upload. Upload buffers are cleared after use/expiry; JSON heap and SDK storage
are not a hardened secret vault.

## Verification

Native tests run the production validator, storage orchestration, upload state
machine, and pinned SDK JSON/TLS libraries. Only flash and entropy are
simulated; ephemeral fictional key fixtures stay in ignored build output. Tool
tests use the actual serial client and exercise private-file and pending-save
behavior.

The opt-in `tests/hardware/setup_settings.py` trial saves fictional Wi-Fi with
MQTT unconfigured, provisions/replaces access, rejects a bad replacement, checks
redaction and camera/display progress, and separately verifies durable readback
after restart. It needs an authorized port/profile, untouched settings, and
private evidence storage. It performs no network traffic. Real connection and
physical power-loss/rescue acceptance are separate steps.

The Windows trial passed on the selected assembly: Wi-Fi-only save, public
certificate/identity readback, explicit re-pairing, invalid replacement, offline
restart, and compatible-update retention. Fourteen native settings scenarios and
72 tooling tests passed for that trial. Calibration storage was not part of that
build; subsequent save/reload evidence is recorded in
[calibration](calibration.md#physical-trial-2026-11-11).
