# Firmware

This is a direct ESP-IDF project for the ESP32-S3. `main/app_main.c` composes
the camera/preview tasks and local startup/progress reporting. The
`monitor_camera` component initializes the recorded OV3660 wiring and exposes
bounded, source-timestamped frame leases. `monitor_preview` copies a fixed-size
thumbnail before release and independently drives the GC9A01 Round Display.
`monitor_calibration` applies and persists validated camera/panel profiles.

`monitor_inspect` adds a bounded native USB service for build/progress/settings
inspection and one requested raw image copy. The same service exposes
authenticated HTTPS inspection and calibration using saved owner trust.
`monitor_settings` owns persistent identity, connection settings, and access
records; `monitor_wifi` applies confirmed Wi-Fi settings independently of
capture/display. `monitor_ota` stages verified images in the inactive slot on a
separate worker through the paired HTTPS service. Application logs are
separately framed diagnostics; use the [USB tool](../docs/usb-inspection.md)
instead of a text-only serial monitor. Capture/preview continue without a
connected client.

Use the SDK pin in `../toolchain.json` and an activated official SDK
environment:

```powershell
idf.py -C firmware build
```

Run that command from the repository root. See
[development](../docs/development.md#firmware-toolchain) for prerequisites and
generated-file handling and refreshing an existing scaffold configuration.
`sdkconfig.defaults` selects the candidate 8 MB flash, octal PSRAM, and native
USB console profile.

The build now reserves two OTA slots and persistent-data regions, includes a
rollback-capable bootloader, and embeds the shared release/build identity. See
[firmware bundles](../docs/firmware-bundles.md) for generated artifacts and
Windows use. [USB installation](../docs/firmware-installation.md) verifies
compatible writes and local startup; [recovery](../docs/firmware-recovery.md)
has a prepared procedure and isolated bench artifacts, with physical acceptance
pending. [OTA staging](../docs/ota-staging.md) is implemented with physical
acceptance pending. Recognition, MQTT publishing, OTA activation, and touch are
not implemented.

Add focused native components under `components/` with their first consumers,
keeping `main/` for composition. Pin external components and retain their
dependency lockfile when introduced. The SDK's generated dependencies and build
products remain ignored.

See [camera capture](../docs/camera-capture.md),
[preview/optics](../docs/preview-and-optics.md), and
[calibration](../docs/calibration.md) for ownership, timing, diagnostics, and
physical evidence. Compilation does not establish boot or hardware acceptance
and does not authorize writing to any device.
