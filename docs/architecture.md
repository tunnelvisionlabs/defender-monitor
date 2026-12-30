# Architecture

## Independent water sensors

The [ESPHome package](../esphome/README.md) runs on a separate ESP32. It reads
the ADS1115, relay contact, and radar, and sends measurements and
[pressure diagnostics](../esphome/water-system-monitor/startup-capture.md) over
the ESPHome native API. The camera firmware has its own build, update path, and
device identity. A pressure rise can occur during a flush, so this sensor alone
cannot establish the panel state.

## Camera monitor data flow

```text
Defender control panel
        | camera in the printed carrier
        v
monitor_camera -> monitor_preview -> Round Display
        |
        +-------> monitor_recognition -> owned observations
        |                                  |
        +-------> monitor_inspect <---------+
                         | USB / authenticated HTTPS
                         ^
                  Windows inspection
                  and calibration tools
```

`monitor_camera` implements bounded raw acquisition and provenance, consumed by
the startup/progress loop composed in `firmware/main/app_main.c`. The SDK owns
one frame buffer; the application borrows and releases it explicitly.
`monitor_preview` copies a bounded thumbnail before that release; a separate
display task owns native LCD operations and its DMA canvas. `monitor_inspect`
shares device metadata and one bounded requested image copy across USB and
authenticated HTTPS, without retaining the camera lease. `monitor_calibration`
validates profiles, queues camera-owner changes, selects local alignment views,
and persists the complete profile independently of network settings. PF/OFF
interpretation is implemented; MQTT reporting remains unimplemented. See
[capture behavior](camera-capture.md) and [preview](preview-and-optics.md).

The [local USB protocol](usb-inspection.md) is the first shared device
connection for calibration and setup. `monitor_settings` now owns independent
versioned identity, connection, and inspection-access records in native NVS,
consumed by bounded [offline setup](device-setup.md) commands. `monitor_wifi`
consumes coherent confirmed snapshots on its own task with native events and
bounded retries. USB/display consume its redacted status. Native HTTPS uses
saved access and certificate trust; the Windows client verifies TLS and logical
identity independently of routing. The authenticated connection also carries
bounded [calibration commands](calibration.md), shared with trusted USB service.
[Recognition](panel-recognition.md) consumes matching validated calibration and
borrowed real frames, and exposes transport-independent observations through
explicit inspection. No MQTT publisher exists.

The [browser editor](calibration-editor.md) runs on a loopback Windows helper.
It retains paired credentials in Python and reuses the existing inspection and
calibration clients. Browser drafts, coordinate transforms, and validation stay
separate from device mutation, with explicit Apply/Save and context/readback
guards. Static snapshots retain their original freshness metadata.

## Responsibilities

| Component             | Responsibility                                                           |
| --------------------- | ------------------------------------------------------------------------ |
| `monitor_camera`      | Sensor configuration and bounded source-frame leases                     |
| `monitor_preview`     | Independent LCD rendering, source freshness, and alignment views         |
| `monitor_inspect`     | Shared snapshots/metadata, USB setup, and USB/HTTPS calibration commands |
| `monitor_calibration` | Validated camera/panel profiles, application, and durable save/reload    |
| `monitor_recognition` | PF/OFF segment decoding, temporal confirmation, and observation validity |
| `monitor_settings`    | Independent identity, connection, and inspection-access records          |
| `monitor_wifi`        | Native station lifecycle from confirmed saved settings                   |
| `monitor_build`       | Exact build identity and storage/hardware compatibility contract         |
| `monitor_ota`         | Authenticated staging, activation, local startup health, and rollback    |

Keep application composition in `firmware/main/`. Introduce focused ESP-IDF
components under `firmware/components/` when the first implementation needs
them. Do not create empty component APIs or allocate tasks before their
requirements are known.

## Project decisions

Use native ESP-IDF with explicit SDK/component pins. The initial compile target
is ESP32-S3. The [board profile](hardware-board-profile.md) records the supplied
assembly's wiring and confirmed memory/sensor facts, separately from unknown PCB
revisions and unmeasured service clearances.

Interpret the panel on the ESP32. Routine reporting should transmit observations
rather than a continuous camera stream. Diagnostic images are explicitly
requested bounded snapshots; private images belong in ignored storage. The
camera microphone is outside the monitoring scope.

The selected Home Assistant boundary is MQTT discovery through its existing
integration. A custom integration requires a concrete unmet need. The
[integration directory](../integrations/mqtt/README.md) records the current
implementation boundary; there is no reporting path yet.

## Storage and installation

The [firmware bundle](firmware-bundles.md) establishes the initial OTA-capable
partition layout, reserved persistent regions, build contract, and generated
distribution artifacts. Calibration has its own bounded version-1 record in the
reserved partition. The [USB installer](firmware-installation.md) consumes the
artifact and inspection contracts to validate writes and confirm local startup.

[OTA staging](ota-staging.md) reuses paired HTTPS commands to authorize a
bounded upload to the monitor. The HTTPS owner feeds one PSRAM mailbox; a
separate worker writes and verifies the inactive application slot. The Windows
sender needs no inbound listener or firewall change. Explicit legacy pulls
remain available for bootstrap. [Activation](ota-updates.md) rechecks the stage,
selects it through native ESP-IDF metadata, and restarts. Local capture/display
and owner progress confirm the candidate independently of network connectivity;
a retained boot watchdog bounds hung startup. No protected settings are
migrated. Staging state and source trust last for that boot/session.
