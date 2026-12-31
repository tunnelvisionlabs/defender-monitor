# Defender RO monitor

A camera-based, non-intrusive monitoring project for a US Water Systems Defender
whole home reverse osmosis (RO) unit and Home Assistant.

The device uses a **Seeed Studio XIAO ESP32S3 Sense** and a **Seeed Studio Round
Display for XIAO**, held over the control panel by a printed carrier. The owner
supplies the Defender and Home Assistant installation.

The separate [ESPHome water system monitor](esphome/README.md) reads pump inlet
pressure, conductivity, a relay contact, and tank distance on a second ESP32. It
reports directly to Home Assistant through the encrypted ESPHome API.

## Camera monitor status

The firmware captures images from the recorded OV3660 profile and shows a live
Round Display preview. Capture and rendering have bounded ownership and source
freshness checks. See [camera capture](docs/camera-capture.md) and
[preview and optical measurements](docs/preview-and-optics.md) for the contracts
and measured hardware evidence.

[Wi-Fi calibration](docs/calibration.md) implements manual camera controls,
validated panel profiles, per-segment alignment outlines, and durable
save/reload. Remote application, saved readback, and independent cold-start
reload pass on the current carrier. The provisional profile marks observed
segments and keeps unobserved geometry unknown. The
[browser calibration editor](docs/calibration-editor.md) adds snapshot overlays,
draggable segment corners, camera tuning, and explicit Apply/Save through a
local Windows helper. Mounted-panel trials passed remote editing, display
alignment, dark-room OFF imaging, and saved-profile reload with the helper
closed. Editable
[mounting fit coupons and a carrier prototype](hardware/mount/README.md) include
measured fit results and printing instructions.

The build produces validated [USB/OTA bundles](docs/firmware-bundles.md) with an
OTA-ready flash layout and exact running-build identity. A
[Windows USB installer](docs/firmware-installation.md) validates targets and
write plans, preserves declared data regions, and confirms local startup.
[USB recovery trials](docs/firmware-recovery.md) passed manual ROM entry,
recovery from an unavailable application and interrupted installation, and cold
startup with retained settings, calibration, and pairing.

[Authenticated OTA staging](docs/ota-staging.md) uploads and verifies an
application in the inactive slot over paired HTTPS, without a Windows listener
or administrator approval. Older firmware needs a one-time upload bootstrap; the
retained legacy pull path uses a temporary Windows HTTPS source. A physical
upload/restart trial passed in an unelevated Windows process with the firewall
enabled and no sender inbound allowance, retaining saved calibration.
[Activation and startup rollback](docs/ota-updates.md) select a verified stage,
confirm local health, and recover a failed candidate. Physical trials passed
updates in both slots, rejection and automatic rollback, retained setup, and an
in-place wireless update at the Defender on independent USB power. Final
shrouded optics, service access, radio performance, power and thermal margins,
and combined recognition/MQTT workloads remain unverified.

[USB inspection](docs/usb-inspection.md) exposes exact build/camera/progress
information and owner-requested private images through a bounded local protocol.
It requires an explicitly selected port and hardware profile.

[Offline USB setup](docs/device-setup.md) saves Wi-Fi/optional broker settings,
stable identity, and inspection pairing/trust. [Wi-Fi](docs/wifi-connection.md)
connects independently with offline correction and local/USB status.
[Authenticated Wi-Fi inspection](docs/wifi-inspection.md) shares the same image
and device contracts, using saved owner trust without MQTT or Home Assistant.

[Pressure-fault and OFF recognition](docs/panel-recognition.md) runs
independently on the ESP32 with calibrated segment geometry, bounded freshness,
and historical results kept separate from current readings. Controlled
fault/recovery coverage does not establish actual panel PF accuracy. MQTT
publishing, other panel modes, TDS recognition, touch behavior, and the complete
light shroud are not implemented. There is no installable Home Assistant
integration. Requirements and implementation order are tracked in the
[MVP Story](https://github.com/tunnelvisionlabs/defender-monitor/issues/1).

This is an observation project: the monitor does not operate the RO controls or
modify its electrical connections or plumbing. Camera observations describe what
the panel shows; they do not independently measure water quality.

## Repository layout

| Path                 | Purpose                                                                              |
| -------------------- | ------------------------------------------------------------------------------------ |
| `firmware/`          | Direct ESP-IDF camera bring-up application and components                            |
| `esphome/`           | Independent water sensor package, configuration example, and reporting guides        |
| `integrations/mqtt/` | MQTT implementation boundary                                                         |
| `hardware/mount/`    | Editable carrier/fit models and measured assembly reference                          |
| `tests/`             | Firmware/tooling regression tests and CAD export checks                              |
| `docs/`              | Architecture, hardware evidence, operating guides, and development                   |
| `local/`             | Ignored private configuration, calibration, images, and evidence; create when needed |
| `toolchain.json`     | Firmware SDK and target selection                                                    |
| `.github/workflows/` | Formatting, firmware compilation, and camera host tests                              |

## Development

Read [AGENTS.md](AGENTS.md) and the [development guide](docs/development.md).
Node and npm are development-only formatting tools; neither is a runtime
requirement for the monitor or Home Assistant.

```powershell
npm ci
npm run check
```

In a shell with the pinned ESP-IDF environment activated, compile the firmware
from the repository root on a fresh configuration:

```powershell
idf.py -C firmware build
```

Compilation does not flash a device. No setup or validation command connects to
the household installation. Firmware builds require a separately installed SDK;
see [toolchain setup](docs/development.md#firmware-toolchain), including the
configuration refresh required for an existing scaffold build.

## Project notes

- [Architecture and boundaries](docs/architecture.md)
- [Hardware facts and constraints](docs/hardware.md)
- [MQTT implementation boundary](integrations/mqtt/README.md)
- [Carrier models and printing](hardware/mount/README.md)
- [Testing and evidence](docs/testing.md)
- [Contribution and writing guidance](docs/contributing.md)

### Local Codex initialization prompt

> Read AGENTS.md and README.md to familiarize yourself with this repository.
> After work that changes repository files, provide a suggested commit message
> in a fenced code block. Leave changes unstaged unless staging is explicitly
> requested; creating a commit requires separate explicit authorization.
