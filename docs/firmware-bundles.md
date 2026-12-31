# Firmware bundles

The build produces a portable initial-install USB bundle and an application-only
OTA payload. Packaging and verification never access hardware or publish a
release. [Authenticated OTA staging](ota-staging.md) transfers and verifies the
application; activation, startup confirmation, and rollback handling are not
implemented. A rollback-capable bootloader is included because an
application-only update cannot add that capability later.

## Build and package

Use the pinned ESP-IDF environment and a fresh configuration as described in
[development](development.md). The firmware version and compatibility contract
come from `firmware/release.json`. The application embeds that contract and
reports its version, full ELF SHA-256, and contract over the startup console.
The ELF digest identifies the exact linked build; the application file digest
identifies the distributed bytes. Rebuilding need not produce identical bytes.

After compiling, run these commands from the repository root:

```powershell
python -m pip install -r tools/requirements.txt
python tools/firmware_bundle.py create --build firmware/build --output artifacts/defender-monitor
python tools/firmware_bundle.py verify --bundle artifacts/defender-monitor
idf.py -C tests/firmware/recovery_fixture build
python -m unittest discover -s tests/tools -v
```

Use `--build` for a separate fresh build directory. For tests against that
directory, set `MONITOR_TEST_BUILD` to its absolute path. Output must be a new
directory; the tool does not replace an existing bundle. The CI verification
workflow builds, tests, and retains the bundle as an artifact without creating a
GitHub release.

The tooling suite also validates an isolated bench-only recovery application;
set `MONITOR_TEST_RECOVERY_BUILD` when its build is outside the default
directory. The [recovery guide](firmware-recovery.md) describes preparation of a
separate kit with a healthy bundle, fault app, and private evidence template. CI
retains that kit separately from the normal USB/OTA bundle. Neither artifact
preparation nor CI performs physical recovery tests.

The manifest includes the parsed partition table, protected regions, exact build
identity, application/bootloader compatibility, image sizes and SHA-256 hashes,
and tooling versions. USB image addresses and flash options come from ESP-IDF's
`flasher_args.json`. The OTA manifest uses the same build/compatibility
metadata, with only `ota/application.bin` as its payload. It contains no
bootloader, partition-table image, or persistent-data image. Hashes establish
integrity; trusted acquisition and authenticated update initiation belong to OTA
staging.

## Windows use without rebuilding

Obtain and extract a bundle from a trusted build. Install Python 3.12, use a
virtual environment, and install its supplied pinned requirements:

```powershell
py -3.12 -m venv .venv
.venv/Scripts/python -m pip install -r requirements.txt
.venv/Scripts/python bundle_tool.py verify --bundle .
```

The supported flashing-tool baseline is esptool 4.12.0 with pyserial 3.5. Use a
USB data cable and the XIAO's native USB connection. Select and confirm the
actual board/profile and port; the examples intentionally contain `PORT` rather
than selecting one automatically. An ESP32-S3 chip response alone does not prove
that the complete XIAO/camera/display assembly matches the selected profile.

For **initial installation only**, after verification and explicit target
selection, run from the extracted bundle directory:

```powershell
$profile = "xiao-esp32s3-sense-ov3660-round-display"
.venv/Scripts/python install_firmware.py --bundle . --port PORT --profile $profile --mode initial plan
.venv/Scripts/python install_firmware.py --bundle . --port PORT --profile $profile --mode initial install
```

The [Windows installer](firmware-installation.md) validates the target and
SDK-derived image addresses, creates separate initial/compatible-update plans,
and verifies the intended running build after writing. Initial installation
resets OTA selection; compatible updates preserve it and write only the running
application slot. Both protect saved-data regions and avoid a full-chip erase.
The raw `usb/flash_args` remains available for advanced service; it does not
provide the installer's target, plan, or startup checks. The reusable
[USB inspection command](usb-inspection.md) can also compare a selected bundle
with the running application. Manual BOOT/RESET recovery is not yet validated.

## Storage and compatibility

Layout `defender-8m-ota-v1` uses the measured 8 MB flash capacity. Each OTA slot
is 3 MiB; the SDK enforces application fit during builds, and packaging checks
both slots again. The generated manifest records the measured image size and
actual addresses, including sector-rounded erase protection. The two-sector
`otadata` region is initialized erased so the SDK boots `ota_0` on first
installation.

`nvs` is reserved for SDK system settings. Separate NVS partitions reserve
`monitor_id` for stable identity, `monitor_cfg` for connection/update-trust
settings, and `monitor_cal` for calibration. `storage_abi` versions their
arrangement. [Settings](device-setup.md) and [calibration](calibration.md)
define the implemented record schemas and save/reload behavior. Ordinary
configuration replacement preserves the independent identity and calibration
records.

The [USB installer](firmware-installation.md) checks the hardware profile,
partition layout, observable storage ABI, image size, and bootloader capability
for the selected operation. Storage owners validate their record formats. A
changed layout or unsupported record format requires a deliberate service
decision; neither update nor storage initialization silently erases it. The
earlier factory-only development layout is incompatible with this layout. No
calibration or connection records existed in that development firmware. Its
application bytes may occupy the newly reserved regions; raw installation does
not initialize them. See the installer and recovery guides for supported write
plans and the limits of compatibility checks without a responding application.

The build enables SDK application rollback and a retained startup watchdog.
[OTA activation](ota-updates.md) confirms local health before accepting a
candidate. The `boot_health: 1` contract requires this startup protocol, in
addition to unchanged hardware/layout/storage ABI and exact bootloader bytes. A
signed image/Secure Boot trust chain is not configured; checksums alone
authenticate neither firmware nor its publisher.

## Initial validation

On 2026-11-10, a fresh ESP-IDF 5.5.5 build on Windows with esptool 4.12.0
produced a 349,920-byte application and a 20,928-byte rollback-capable
bootloader. The application uses about 11% of either 3 MiB slot. All 19
distribution tests passed under Python 3.12.14, and the standalone tool verified
the generated bundle. This established compilation and artifact consistency
before physical installation. Subsequent
[USB inspection trials](usb-inspection.md) record installation of this layout;
[installer evidence](firmware-installation.md#validation-evidence) records the
later initial-install and compatible-update trials.

References:
[ESP-IDF partition tables](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32s3/api-guides/partition-tables.html),
[OTA and rollback](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32s3/api-reference/system/ota.html),
and
[esptool firmware distribution](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/esptool/flashing-firmware.html).
