# Firmware

This is a direct ESP-IDF project for the ESP32-S3. `main/app_main.c` composes
the camera/preview tasks and local startup/progress reporting. The
`monitor_camera` component initializes the recorded OV3660 wiring and exposes
bounded, source-timestamped frame leases. `monitor_preview` copies a fixed-size
thumbnail before release and independently drives the GC9A01 Round Display. No
touch, Wi-Fi, MQTT, private configuration, or calibration is initialized.

`monitor_inspect` adds a bounded native USB service for build/progress/settings
inspection and one requested raw image copy. Application logs are separately
framed diagnostics; use the [USB tool](../docs/usb-inspection.md) instead of a
text-only serial monitor. Capture/preview continue without a connected client.

Use the SDK pin in `../toolchain.json` and an activated official SDK
environment:

```powershell
idf.py -C firmware build
```

Run that command from the repository root. See
[development](../docs/development.md#firmware-toolchain) for prerequisites and
generated-file handling and refreshing an existing scaffold configuration.
`sdkconfig.defaults` selects the candidate 8 MB flash, octal PSRAM, and native
USB console profile. Cold startup and five-minute camera-only capture have
passed on the supplied assembly; optical and full-system checks remain open.

The build now reserves two OTA slots and persistent-data regions, includes a
rollback-capable bootloader, and embeds the shared release/build identity. See
[firmware bundles](../docs/firmware-bundles.md) for generated artifacts and
Windows use. OTA execution and safe update/recovery remain unimplemented.

Add focused native components under `components/` with their first consumers,
keeping `main/` for composition. Pin external components and retain their
dependency lockfile when introduced. The SDK's generated dependencies and build
products remain ignored.

See [camera capture](../docs/camera-capture.md) and
[preview/optics](../docs/preview-and-optics.md) for ownership, timing, targets,
diagnostics, and physical checks. A five-minute combined-driver trial passes;
combined cold-start diagnostics also pass. The owner confirms corrected visible
orientation and colors on the current USB-down revision, which also passes board
startup. Clean panel behavior is accepted provisionally for continued design;
the initial shielded trial was not performed. Preview host execution remains
blocked by local Windows policy. This is not deployment firmware. Compilation
does not establish boot or hardware acceptance and does not authorize writing to
any device.
