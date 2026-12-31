# USB recovery bench procedure

Physical trials with ESP-IDF 5.5.5 passed on the OV3660 Sense/Round Display
assembly and prototype tray: manual ROM entry, compatible update, recovery from
the unavailable-application fixture, recovery from an interrupted write, and
cold startup with the original authenticated Wi-Fi pairing. Both buttons were
reachable without removing the tray or separating boards. Final shroud access
and electrical supply margin remain unverified.

The interrupted image was read back in full and differed from the complete
application; a failed transfer alone was not counted as an induced fault.
Identity, configuration, and calibration partitions matched their baseline
bytes. The SDK system NVS difference was confined to radio-calibration data.
Decoded settings and the full saved calibration also matched after recovery.
Restores entered through manual ROM mode required RESET without BOOT, or a
normal power cycle, after successful flash verification. Keep that step
available when the installer's automatic startup confirmation times out.

Recovery restores a known-compatible monitor application. It does not operate
the Defender, implement OTA, reset owner settings, or establish recognition
accuracy.

## Prepare without moving the monitor

Use the pinned SDK and Python requirements from [development](development.md)
and [bundles](firmware-bundles.md). Build normal firmware, then the isolated
bench fixture in a separate directory, from the repository root:

```powershell
idf.py -C firmware build
idf.py -C tests/firmware/recovery_fixture build
python tools/prepare_recovery.py create --build firmware/build --fixture-build tests/firmware/recovery_fixture/build --output artifacts/usb-recovery
python tools/prepare_recovery.py verify --kit artifacts/usb-recovery
```

For an existing build, substitute its directory. Use a new output directory;
preparation never replaces an existing kit. It opens no device or network. The
kit includes a validated `healthy/` USB bundle, one distinct fault application,
the exact build/image hashes, SDK/tool versions, real partition addresses, a
copy of this procedure, and an evidence template with every case `not_run`.
Generated binaries remain ignored; retain the editable fixture and tooling.

The fixture is a valid ESP32-S3 application that sleeps without starting the
monitor console, camera, display, network, or persistent storage. It has a
distinct project/version and no monitor release contract, so normal monitor
bundle validation rejects it. It does not deliberately disable USB, and ROM
messages or an enumerated USB port may remain. This tests unavailable
application services; a real crash or electrically failed board is a different
failure. **Never flash its build directory's bootloader, table, or flash_args.**
Only the checked application copied to `faults/` is a trial artifact.

Keep an independently known-working compatible bundle as well as the candidate
kit. Before the visit, check that its layout/storage ABI and saved record
formats match the installed build. A successful build alone does not make a
candidate a known-working rescue image. Hashes prove integrity, not provenance.

## Start the USB visit: access and baseline

1. Obtain explicit confirmation of the connected XIAO, native USB port, and the
   planned fault writes/recovery. A build or this procedure is not flashing
   authorization. Use a known data cable; leave the external antenna connected.
   Close serial viewers and helpers that could own the port.
2. With power disconnected, identify the XIAO's actual BOOT and RESET buttons.
   Record whether they are reachable with the Sense/display stack and carrier
   assembled, and any necessary removal/reassembly. Do not press Defender
   controls. Board separation, if necessary, occurs unpowered without pulling
   the camera ribbon or antenna cable. Final shroud clearance remains a later
   installed-hardware check.
3. Create a private `local/recovery-visit/` directory and copy the kit's
   `evidence-template.json` there as `evidence.json`. Record the board markings,
   OV3660, display/KE switch positions, antenna, carrier revision, cable,
   Windows version, Python/esptool/pyserial versions, kit hashes, and every
   actual port. Never put device identities, addresses, raw logs, captures,
   trust files, or calibration in the public issue or repository.
4. While the healthy application runs, use [USB inspection](usb-inspection.md)
   against the exact bundle. Record its boot ID, running/selected slot, layout,
   storage ABI, camera/display counters, and network/HTTPS/settings status.
   Export the saved calibration using [calibration](calibration.md), and retain
   the existing private owner trust file unchanged. Record the logical identity
   and settings revisions/status without printing credentials.
5. Read back protected flash regions to private files before fault injection.
   Record lengths and SHA-256s. The kit manifest lists the four protected NVS
   regions; the healthy manifest also locates PHY and OTA metadata. Preserve a
   baseline partition-table and OTA-data readback to explain slot selection.
   These files may contain secrets. Use an explicitly selected port and the
   pinned esptool; never `erase_flash`, restore a whole flash dump, force a
   security override, or change fuses as an ordinary rescue step.

For example, after confirming `PORT`, this readback loop stops application
execution and leaves ROM download active; it writes no flash. Commands below are
**bench-only**, not routine checks. Substitute a new case directory for each
before/after readback; never overwrite evidence:

```powershell
$kit = (Resolve-Path artifacts/usb-recovery).Path
$profile = "xiao-esp32s3-sense-ov3660-round-display"
$port = "PORT"
$caseDir = New-Item -ItemType Directory local/recovery-visit/baseline-flash
$manifest = Get-Content "$kit/healthy/manifest.json" -Raw | ConvertFrom-Json
foreach ($region in $manifest.persistent_regions) {
    python -m esptool --chip esp32s3 --port $port --baud 115200 --after no_reset read_flash $region.offset $region.size "$caseDir/$($region.label).bin"
    if ($LASTEXITCODE -ne 0) { throw "Readback failed; stop the trial" }
}
Get-FileHash "$caseDir/*.bin" -Algorithm SHA256
```

Store table/OTA/PHY reads with the same `read_flash OFFSET SIZE FILE` command,
using their actual manifest addresses and lengths. Readbacks via ROM cannot
demonstrate usable records: compare decoded calibration and settings status
after recovery too. SDK NVS/PHY may legitimately change across normal boots;
investigate differences instead of treating any raw hash match or mismatch as
proof of complete functional retention. Any changed owner configuration or
identity requires an explanation before acceptance.

## Enter ROM download manually

The
[XIAO manufacturer's procedure](https://wiki.seeedstudio.com/xiao_esp32s3_getting_started/#bootloader-mode)
is to hold BOOT while connecting the USB data cable, then release BOOT. If
already powered, hold BOOT, press and release RESET, then release BOOT.
[Espressif's boot-mode reference](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/advanced-topics/boot-mode-selection.html)
explains that BOOT holds GPIO0 low at reset to select the ROM downloader. This
route does not depend on the monitor application or its setup console.

In Windows Device Manager, check which port appeared for the connected board;
native USB Serial/JTAG uses VID/PID `303a:1001`. The COM number can change after
mode changes or restart. Reselect the actual port explicitly, rather than
assuming the earlier number or scanning for a replacement. If absent, try the
manufacturer's hold-BOOT/connect sequence with the confirmed data cable. Record
the working sequence and any required board access. Do not install a different
factory/UF2 bootloader as part of this rescue.

## Restore a compatible healthy application

From the repository, after manually entering ROM if needed:

```powershell
python "$kit/healthy/bundle_tool.py" verify --bundle "$kit/healthy"
python "$kit/healthy/install_firmware.py" --bundle "$kit/healthy" --port $port --profile $profile --mode initial plan
python "$kit/healthy/install_firmware.py" --bundle "$kit/healthy" --port $port --profile $profile --mode initial --progress install
```

Check each exit code; stop on rejection. `plan` requests restart, so re-enter
ROM/reselect the port if needed before `install`. Initial mode writes the
healthy bootloader, partition table, erased OTA selection, and `ota_0` app. It
preserves protected data and the other app slot but deliberately resets boot
selection. Use it here only with the recorded compatible layout and formats.
With no application console, the installer cannot establish the old storage ABI
or parse every saved record. It cannot prove compatibility of unknown firmware;
stop and plan a migration if that history is uncertain.

The installer checks flash readback and advancing camera/display counters from
the exact expected ELF. If Windows changes ports, confirmation may time out:
select the new port and inspect against the same bundle. After manual ROM entry,
RESET without BOOT held (or a power cycle) may be necessary to leave download
mode; record whether it was required. A verified write with no confirmed startup
is not a recovery pass.

## Controlled cases, in order

Run each case only after the preceding healthy baseline has been restored and
checked. Retain before/after evidence separately.

1. **Compatible update.** Run the normal installer's `compatible-update plan`
   and `compatible-update --progress install` against the healthy bundle.
   Confirm the current slot only was written, exact build and advancing local
   capture/display, and retained records. This is the ordinary update control.
2. **Application services unavailable.** First obtain a fresh successful
   `compatible-update plan`. Record the returned app write offset and check it
   matches the inspected running slot and the kit's slot list. With the same
   target/selection and no intervening update, verify the kit again, then write
   **only** the kit's fault app to that offset:

   ```powershell
   $slotOffset = "OFFSET_FROM_CONFIRMED_PLAN"
   python -m esptool --chip esp32s3 --port $port --baud 115200 write_flash $slotOffset "$kit/faults/console-unavailable.bin"
   ```

   Stop if flashing fails. Reset without BOOT if required. Confirm the monitor
   inspection protocol and advancing preview are unavailable; an old LCD image
   is not progress. Then enter ROM manually using the actual buttons and restore
   the healthy bundle as above. Record flash verification, exact build,
   recovered local progress, and retained records. If another valid slot boots
   instead, record fallback; the intended failure was not established.

3. **Interrupted compatible installation.** Restore/confirm the healthy app,
   then start its normal `compatible-update --progress install`. When stderr
   reports `transferring`, disconnect USB during the app transfer and let the
   command fail. The event marks entry to the write attempt; it does not prove
   any byte was erased/written. Reconnect with BOOT held, explicitly select the
   port, and read back the attempted app range. Compare its hash with the
   bundle. A full matching image or a failure before transfer does not prove
   interruption; mark the fault not induced and repeat if needed. Do not
   interrupt an initial-mode bootloader/table write. Manually restore the
   healthy bundle; confirm the same recovery and retention checks. There is no
   automatic reconnect/resume to a potentially different target.
4. **Cold start and existing trust.** Disconnect power for at least five
   seconds, reconnect, and require a new boot session with advancing preview,
   independent local operation, and the saved compatible calibration revision,
   camera controls, regions, and segment corners. Confirm automatic Wi-Fi
   reconnection and authenticated inspection using the original owner file,
   logical identity, and certificate trust. Do not re-pair to make this pass. A
   changed DHCP address is allowed; select it explicitly. Preserve/read back any
   existing MQTT/update-trust record without requiring a broker or Home
   Assistant. Wi-Fi configured with MQTT unconfigured is a valid case.

## Evidence and failure decisions

For each case, set `pass`, `fail`, or `not_run` in the private evidence copy;
record what actually happened, times, before/after boot/build identities,
flashed offsets/hashes, readback hashes, record comparisons, port changes,
button access, local-screen observations, and private evidence paths. If a fault
was not induced, explain it and leave that recovery case `not_run`. Do not mark
all cases passed from one successful flash. Reuse protected-record evidence in
later integration checks only while layout/schema remain compatible.

Missing ROM enumeration, unknown/malformed partition data, incompatible records,
security restrictions, flash verification failure, or unconfirmed startup stay
actionable failures. Keep evidence and stop; never silently erase settings,
replace identity/trust, or factory-reset to get a pass. Any destructive reset or
schema migration requires a separate explanation and explicit request before
data loss. Publish only a redacted summary of actual results. Recovery remains
open until the physical cases are completed and closure is authorized.
