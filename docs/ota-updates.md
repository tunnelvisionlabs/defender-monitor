# OTA activation and rollback

The owner can activate a verified stage over paired HTTPS. Native ESP-IDF
selects the inactive slot, boots it once as pending verification, and retains
the previous confirmed application. Startup confirms the candidate only after
local software health passes. Failed health or a reset before confirmation
returns to the previous image. No additional update credential, persistent
journal, storage migration, or Home Assistant dependency is introduced.

Physical trials on the OV3660 Sense/Round Display stack passed healthy updates
in both slots, health-deadline rejection, retained-watchdog recovery from a
startup stall, immediate rejection, and manual RESET while pending confirmation.
A healthy update after rollback and another beside the Defender on independent
USB power also passed. Original pairing, identity, saved settings, and saved
calibration were retained, with fresh capture/display progress after recovery.
Final shroud, MQTT/Home Assistant workload, and electrical/thermal margins
remain unverified.

## Windows operation

Use the [portable bundle](firmware-bundles.md), pinned Python requirements,
confirmed owner trust file, and the explicit addresses described in
[staging](ota-staging.md). The examples are fictional:

```powershell
$profile = "xiao-esp32s3-sense-ov3660-round-display"
$connection = @("--address", "192.0.2.10", "--trust-file", "local/owner.json", "--profile", $profile)
python update_firmware.py @connection update --bundle . --receipt local/update-01.json
```

`update` stages, activates once, and observes the result. The default transfer
uses outbound authenticated HTTPS, with no sender listener, administrator
prompt, or inbound firewall rule. Older firmware needs the one-time
[upload bootstrap](ota-staging.md#one-time-bootstrap-and-legacy-pull). To
inspect a completed stage before activating it, use `stage_firmware.py stage`
first, then:

```powershell
python update_firmware.py @connection activate --bundle . --receipt local/update-01.json
python stage_firmware.py @connection status
python update_firmware.py @connection wait --receipt local/update-01.json
```

From the repository, prefix the tools with `tools/`. Receipt paths must be
inside the ignored private root (`local/` by default). Before sending
activation, the helper exclusively creates and flushes an intent receipt
containing the logical identity, source boot, request, previous/candidate ELF
hashes, and candidate contract. It contains no credential. Existing receipts are
preserved; choose a new filename for each attempt. The helper requires a
different ELF hash from the running build so rollback can be distinguished from
success.

Exit 0 means the exact candidate is confirmed with fresh progress. Exit 2 means
the previous build recovered and native metadata identifies this rejected
candidate. Exit 1 means unconfirmed or rejected. An unreachable monitor, frozen
counters, pending native state, a different build, or an unrelated historical
failure cannot establish success. `wait` performs reads only and can resume
verification with the receipt after a lost reply or an address change. The
helper polls for 120 seconds; individual inspection requests retain their
20-second transport bound, so the last request can extend that polling budget.
It never repeats activation automatically.

## Startup and compatibility guarantees

Activation operation 18 binds the staged request ID, candidate ELF, logical
identity, boot ID, and generation. It is serialized with staging/cancellation.
The worker rechecks the descriptor, complete flash digest, embedded contract,
partition table, bootloader, and unchanged boot selection before calling
`esp_ota_set_boot_partition`. It then reports `restarting` and resets after a
one-second response grace, independently of client acknowledgement. Once
activation is accepted, other settings/calibration/update mutations are blocked
until restart. No application or protected NVS bytes are written by activation.

Health starts as the first `app_main` action. Two seconds of observed progress
must include advancing camera and display counters, source timestamps no more
than one second old, valid settled camera controls, live preview, initialized
inspection services, and recent network/OTA owner-loop progress. Network
association, internet, MQTT, readable panel content, and valid calibration
geometry are not required. Protected connection/identity/pairing records must
load or be explicitly absent for setup. A compatible saved calibration must
settle on a fresh frame. Missing, malformed, or incompatible calibration remains
explicitly uncalibrated/incompatible, with the saved record untouched;
allocation and storage-open failures cannot pass. Health does not prove visible
LCD pixels, optical alignment, recognition accuracy, or radio reachability.

The application rejects a pending candidate at a 30-second startup deadline. The
bootloader's RTC watchdog stays armed, without feeding, through startup,
including initialization before `app_main`. Its nominal 60-second interval from
boot bounds a blocked initializer or confirmation call; actual hardware timing
remains to be measured. Successful local health marks the candidate valid and
disables that startup watchdog. Failed confirmation writes never cause
confirmation. Reset/power loss while pending lets the bootloader abort the
candidate. A previously confirmed baseline that fails health stays available for
read-only diagnosis, with mutations blocked; this startup mechanism is not a
continuous operating-health watchdog.

Status retains the transfer `state` and separately reports `boot_state`
(`starting`, `pending_confirmation`, `confirmed`, `rolled_back`, or `failed`),
`healthy`, `health_reason`, and the native rejected-image ELF hash when
available. The round display alternates this feedback with network information.
The Windows helper additionally checks stable native `valid` selection, a new
boot, the exact running build, and two advancing fresh capture/display
snapshots. No old image or observation is renewed during disconnection. Native
rollback metadata is historical evidence, correlated with the private receipt's
candidate.

Candidates require `boot_health: 1`, the same hardware/layout/storage ABI, and
exact installed bootloader/partition bytes. Older pre-activation firmware needs
the planned USB bootstrap with the new watchdog-capable bootloader. Use the
existing installer's reviewed `initial` service plan to replace those boot
regions while preserving reserved saved-data regions; a compatible application
update deliberately refuses a different bootloader. No wireless bootloader,
layout change, irreversible migration, or saved-data erase is supported.

## Repeatable bench trials

Complete [USB rescue](firmware-recovery.md) first, with the actual target
confirmed, protected data backed up privately, a known-good bundle available,
and ROM-loader access verified. Keep rescue available throughout activation
trials. Do not use the console-failure USB fixture as an OTA candidate.

The firmware supports explicit bench builds using
`-DMONITOR_OTA_TEST_FAULT=healthy|health|hang|reset`; the default is `none`. Use
a separate build/config directory for each, with the pinned SDK and fresh
defaults, for example:

```powershell
idf.py -C firmware -B .cache/ota-health -D SDKCONFIG="$PWD/.cache/ota-health/sdkconfig" -D MONITOR_OTA_TEST_FAULT=health build
python tools/firmware_bundle.py create --build .cache/ota-health --output artifacts/ota-health
```

`healthy` supplies a distinct healthy ELF for successive-slot checks; `health`
withholds local health until the 30-second rejection; `hang` blocks before
camera/storage initialization and relies on the retained RTC watchdog; `reset`
rejects immediately. Fault behavior applies only to a pending OTA boot. These
are deliberate trial artifacts, never release candidates. Keep their bundle
names, exact ELF hashes, bootloader digests, and receipts with private trial
evidence; verify identical bootloader/table bytes across the trial set.

With the verified rescue path available, exercise successful activation in both
slots, all failure fixtures, power/reset before confirmation, interrupted
transfer and activation, and another healthy OTA after rollback. Check unchanged
protected records, pairing/identity, calibration, fresh capture/display, and
record actual reconnect/rejection times, memory minima, and stack margins.
Repeat one healthy update after returning the monitor to the Defender on
independent power. Broker/HA freshness and final shroud workload remain separate
integration acceptance.

Native controller tests use real production logic with simulated SDK/flash/
clock boundaries. Windows tests use real local TLS, verified bundles, and a
fictional reboot peer, including a second checksum-valid SDK-derived image.
These checks do not establish physical flash-power-loss behavior or watchdog
timing. Native metadata/rollback and retained watchdog behavior follow the
[ESP-IDF OTA](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32s3/api-reference/system/ota.html)
and
[watchdog](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32s3/api-reference/system/wdts.html)
contracts.
