# Windows USB installation

The installer validates a portable bundle, explicitly selected native USB
Serial/JTAG port and hardware profile, observable chip/revision/flash facts, and
a sector-aware write plan before writing flash. It then verifies the flash
bytes, requests restart, and confirms the exact expected running ELF identity
and advancing camera/preview counters. Wi-Fi, MQTT, and valid calibration are
not required to establish this local startup result. This is not confirmation of
working recognition or Home Assistant reporting.

## Commands

Use Python 3.12 with the bundle's pinned esptool 4.12.0/pyserial 3.5
requirements. No local SDK or rebuild is required. From an extracted trusted
bundle:

```powershell
python -m pip install -r requirements.txt
$profile = "xiao-esp32s3-sense-ov3660-round-display"
python install_firmware.py --bundle . --port PORT --profile $profile --mode initial plan
python install_firmware.py --bundle . --port PORT --profile $profile --mode initial install
```

Substitute the actual, explicitly confirmed port. From the repository, use
`python tools/install_firmware.py` and the chosen bundle directory instead. The
`plan` operation accesses the selected target through its ROM loader and
requests a restart; it changes no flash. It is an opt-in live-device operation,
not a routine repository check. Neither command scans for or selects a device.
The supported interface has USB VID/PID `303a:1001`; other interfaces are
rejected. Chip/flash detection does not prove the full XIAO/camera/display board
identity. The owner selects that profile, and application inspection supplies
additional detected hardware and driver facts.

For a compatible application update, use:

```powershell
python install_firmware.py --bundle . --port PORT --profile $profile --mode compatible-update plan
python install_firmware.py --bundle . --port PORT --profile $profile --mode compatible-update install
```

Initial installation writes the separate SDK-derived bootloader, partition
table, erased OTA selection metadata, and `ota_0` application. It preserves all
declared settings/calibration/identity regions, PHY data, and recognized data
regions from a previous valid partition table. It rejects overlaps with those
regions. It does not initialize saved-data partitions, migrate incompatible
data, or perform a whole-device erase. A blank partition table is supported; an
unreadable nonblank table requires a separate service decision.

Compatible updates require working application inspection, matching layout and
storage ABI, an exact partition-table match, and the installed bootloader bytes
matching the bundle's known rollback-capable bootloader. They write only the
currently running application slot, including when it is `ota_1`. The inactive
slot, bootloader, partition table, OTA selection, and all saved-data regions
remain untouched. Sector-rounded erase ranges are checked before writing. An
in-place USB application update can require manual rescue if interrupted; the
inactive-slot resilience and automatic rollback are provided by the
[OTA workflow](ota-updates.md), whose physical acceptance is separate.

Before update, inspection captures the SDK-selected boot partition, running
image state, and a consistent OTA-data digest. ROM inspection verifies the same
digest after stopping the application. A changed boot selection, a pending or
failed candidate, or an inconsistent running slot is rejected. Erased OTA data
is accepted only with the initial `ota_0` selection. No partial-transfer retry
automatically reconnects and resumes writing to a possibly changed target.

Bootloader build timestamps are disabled so equivalent builds retain a stable
bootloader fingerprint. Older timestamped development bootloaders require one
explicit initial/service installation of the new bundle, preserving saved-data
regions. Other bootloader changes also require a deliberate service operation;
compatible-update mode never installs one silently.

## Results and failure recovery

The result distinguishes planning, transfer, flash verification, restart, and
application confirmation. Startup confirmation allows 20 seconds with short
per-request USB timeouts. A valid setup-needed state may still confirm local
startup. A missing/wrong build, a frozen acquisition/display path, an unchanged
known boot session, or an unreachable selected port remains unconfirmed even
after flash verification succeeds. The result does not imply that pixels are
visibly correct or that panel recognition works.

Invalid bundles/profiles/ports and mismatched observed targets cannot start a
flash write. Secure Boot/encrypted-download targets are rejected; security
overrides and fuse changes are not provided. Failed preflight may leave the
device in its ROM loader; retry the explicitly selected valid workflow or
request a reset. An interrupted write or failed restart may require the manual
BOOT/RESET [USB rescue procedure](firmware-recovery.md). Manual recovery from an
unavailable application and an incomplete image passed on the assembled board
and prototype tray, with retained settings and calibration. After a manually
entered ROM restore, a RESET without BOOT or normal power cycle was needed to
start the verified application; an automatic confirmation timeout does not
justify immediately repeating the flash write.

If Windows assigns another port after restart, explicitly select the new port
and inspect against the chosen bundle. The installer does not silently choose
another device or treat lost contact as successful startup. A changed layout or
storage format requires a separately planned migration/reset; initial mode is
not an override for incompatible observed monitor formats.

The pinned esptool APIs operate on one connection for chip probing, flash reads,
writing, and readback. Artifact bytes are captured and rechecked after bundle
validation, so a changed source file cannot alter an approved write plan. Normal
flashing diagnostics are suppressed in favor of the installer's staged results;
private raw evidence belongs in ignored `local/` storage.

Use `--progress` to emit flushed transfer/verification stage events to stderr
while preserving the final JSON result on stdout. `transferring` means a write
attempt is beginning, not that bytes have reached flash. This helps time the
opt-in interrupted-installation trial; a failed attempt never implies recovery
or successful startup.

## Validation evidence

The Windows initial installation and compatible update were exercised on the
selected XIAO assembly with SDK 5.5.5. Both confirmed the intended application,
a restarted session, and advancing camera/display counters. The compatible
update wrote only the running application slot. The separate
[recovery trials](firmware-recovery.md) also verified saved-settings retention,
manual ROM rescue, and cold startup using the original Wi-Fi pairing.

Two fresh build directories produced the same bootloader fingerprint with build
timestamps disabled. Installer regression tests exercise real generated bundles
with simulated flash, serial I/O, and time, including an alternate running slot,
protected data, interrupted writes, and failed startup confirmation.
