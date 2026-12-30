# Water system monitor

This ESPHome package runs on an ESP-WROOM-32 development board (`esp32dev`). It
sends sensor readings to Home Assistant through the encrypted native API. It
runs independently of the XIAO camera application in
[`firmware/`](../firmware/README.md). Each device needs its own firmware.

## Inputs and reporting

| Input             | Connection                                 | Reported value                                        |
| ----------------- | ------------------------------------------ | ----------------------------------------------------- |
| ADS1115           | I²C address `0x48`, SDA GPIO21, SCL GPIO22 | Shared converter for the two analog inputs            |
| WIKA A-10         | A0, 4–20 mA across 120 Ω                   | Pump inlet pressure, 0–100 psi                        |
| Myron L 758II-111 | A1, 10 kΩ series and 3.3 kΩ to ground      | Conductivity, 0–50 µS/cm for a 0–10 V recorder output |
| Myron relay       | GPIO27, active low with pull-up            | Relay energized after 50 ms debounce                  |
| Hi-Link LD8001H   | ESP32 RX GPIO25, TX GPIO26, 115200 8N1     | Filtered and raw distances in metres                  |

These are the input circuit assumptions. The firmware expects the shunt and
divider to be present. Both analog channels use single-ended measurements.

- **Pressure** is sampled every 50 ms. It reports a 1 psi change or a 60 s
  refresh, normally at most once per second. A reading from 3.90 through 4.00 mA
  latches zero until at least 4.05 mA. Outside 3.90–20.00 mA the reading becomes
  unknown and the latch clears. Validity and zero transitions report
  immediately.
  [Startup, retry, and shutdown capture](water-system-monitor/startup-capture.md)
  adds 100 ms live reporting slots, two startup traces, one shutdown trace,
  summary diagnostics, and adjustable recognition thresholds. The
  [pressure phase and recovery guide](water-system-monitor/startup-capture.md#home-assistant-diagnostics)
  explains the current interpretation and how to check it after a reconnect.
- **Conductivity** is sampled every second and reports a 0.5 µS/cm change or a
  60 s refresh. A recorder voltage at or below 5 mV, above 10 V, or missing for
  5 s yields an unknown reading. The voltage diagnostic reports the
  reconstructed recorder voltage. Loop voltage, loop current, and recorder
  voltage refresh every 60 s and report validity changes.
- **Radar** blends consecutive three-second averages above 20 psi and trims
  isolated extremes when enough frames arrive. Otherwise, a falling water level
  reports at the next check. Only small apparent refills are held. See the
  [distance rules, frame rate, and paired trace actions](water-system-monitor/radar-reporting.md).

## Local calculations

The monitor calculates from its own sensor reports, including during a Wi-Fi or
Home Assistant disconnect. Edit the numbers under the device's configuration in
Home Assistant. Accepted changes take effect locally without reflashing. ESPHome
batches preference writes. Allow the normal flash write interval (1 minute by
default) before removing power. Invalid edits leave the last accepted settings
in place. A missing or invalid saved value restores its default. After reboot,
measurements wait for fresh sensor reports.

### Tank volume

For a vertical tank with constant cross-sectional area, enter both settings in
the [tank package](water-system-monitor/tank.yaml). Both start at zero.

| Setting              | Value                                                                     |
| -------------------- | ------------------------------------------------------------------------- |
| Tank Empty Distance  | Radar distance at usable empty, 150–40,000 mm in whole millimetres        |
| Tank Volume per Inch | US gallons per inch of level change, 0.0001–100 gal/in in steps of 0.0001 |

To find the scale, divide a known change in US gallons by the corresponding
level change in inches. Zero explicitly unsets either setting. Until both are
configured and Radar Distance is supported, both volumes remain unknown.

**Tank Volume Relative to Empty** is the signed diagnostic. Subtract the
unrounded radar distance in millimetres from Tank Empty Distance, divide by
25.4, and multiply by Tank Volume per Inch. **Available Water** floors negative
results at zero and has no upper cap. For example, with 1,000 mm and 2 gal/in,
distances of 974.6, 1,000, and 1,025.4 mm give signed volumes of +2, 0, and −2
gal and available volumes of 2, 0, and 0 gal.

The calculation uses each supported filtered distance once, before client
rounding. It recovers whole millimetres represented as floating-point metres so
exact empty and full thresholds remain inclusive. Distinct fractional averages
retain their precision. An unchanged level remains usable until the radar
reports loss. Changing either setting recalculates both outputs from the
supported distance at its original observation time. An edit or recovery
establishes a new baseline. Neither it nor an unchanged refresh counts as
movement.

[Tank Net Discharge and its diagnostics](water-system-monitor/tank-rates.md) use
timed changes in Available Water. Positive rates indicate drawdown.
[Estimated Water Demand](water-system-monitor/tank-rates.md#estimated-water-demand)
uses the same observations and shows when the estimate assumes production. Both
rates are part of the optional tank package.

[Defender refill supervision](water-system-monitor/refill.md) also uses this
package. Set the full volume to distinguish a normal stop from a refill that
ended early. Set the start volume below the observed float variation to enable
request and overdue monitoring. Home Assistant supplies optional UTC time for
verified completions. Supervision also works without a client.

The [water reserve forecasts](water-system-monitor/reserve.md) show how long the
available gallons would last with expected operation and without further
production. Each estimate has its own status. A filling tank can still have a
finite reserve without refill. The
[standalone replay](water-system-monitor/reserve-replay.md) shows how much the
estimates can lag a sudden change in consumption.

[Sustained Water Loss](water-system-monitor/water-loss.md) shows the last
confirmed background loss and its age. Separate diagnostics track the quiet
period in progress. A draw can end that period while the reading stays visible.

### Estimated TDS

**Estimated TDS** reports estimated total dissolved solids in ppm. The
[TDS package](water-system-monitor/tds.yaml) multiplies the unrounded local
**Myron Conductivity** reading in µS/cm by **TDS Conversion Factor**. This
water-specific factor starts at 0.55. Enter a value from 0.01 through 1.00 in
steps of 0.01. For example, 20.5 µS/cm gives 11.275 ppm at 0.55. Changing the
factor to 0.50 immediately gives 10.25 ppm from that same reading.

The estimate follows conductivity reports. An edit uses the most recent report
and leaves the original measurement and its schedule unchanged. Zero
conductivity gives zero ppm. An invalid recorder signal or a 5 s input timeout
clears the estimate. A new factor can be saved during an outage, but the result
stays unknown until conductivity recovers. Loss of either radar or conductivity
leaves the other calculation independent.

### Optional builds

Both calculations are included by default. To omit either one at build time, add
its substitution to the node entry file. With both set to false the original
sensors remain available.

```yaml
substitutions:
  enable_tank_volume: "false"
  enable_estimated_tds: "false"
```

## Private configuration

Use ESPHome 2026.11.2 in a separate Python environment. The package pins ESP-IDF
5.5.5 for the original ESP32. Keep each node's entry file and `secrets.yaml`
together under ignored `local/`. To start a new node, run these commands from
the repository root in the activated environment.

```powershell
python -m pip install -r esphome/requirements.txt
New-Item -ItemType Directory -Path local/esphome
Copy-Item esphome/examples/water-monitor.yaml local/esphome/water-monitor.yaml
```

Edit the copy's name, friendly name, and setup access point SSID. It imports
[the shared package](water-system-monitor.yaml) directly. Keep the example's
directory depth or adjust its relative include. For an existing device, preserve
its names and credentials so Home Assistant and OTA retain access. Keep
`esphome/` free of local overrides and secret files.

Supply these three keys in `local/esphome/secrets.yaml` for the example.

| Key                  | Value                                         |
| -------------------- | --------------------------------------------- |
| `api_encryption_key` | Base64-encoded 32-byte native API key         |
| `ota_password`       | Device's ESPHome OTA password                 |
| `setup_ap_password`  | Password for the fallback Wi-Fi setup network |

Wi-Fi provisioning uses Improv Serial or the captive portal. The package
contains no home network settings. The ESPHome API uses a 20 ms batch delay.
Both Wi-Fi and API reboot timeouts are disabled so local sampling can continue
during a disconnection. Pressure traces reside in RAM.

## Build and test without a device

The [example build check](../tests/esphome/check_build.py) creates temporary
credentials and compiles a fictional node. Use the generated build for tests
only. The check compares resolved component versions and registry hashes with
[`components.lock`](components.lock). ESPHome generates the native
`dependencies.lock` in the build directory with a machine-specific path to
Improv. The portable check reads Improv's version from its library manifest.

With CMake, Ninja, and a host C++17 compiler available, run from the repository
root in the same Python environment.

```powershell
python tests/esphome/check_build.py
python tests/esphome/check_build.py --base-only
$components = '.cache/wm/.esphome/build/example-water/managed_components'
cmake -S tests/esphome -B .cache/wm-host -G Ninja `
  "-DARDUINOJSON_INCLUDE_DIR=$components/bblanchon__arduinojson/src"
cmake --build .cache/wm-host
ctest --test-dir .cache/wm-host --output-on-failure
```

The host suites exercise the production headers with synthetic UART frames,
voltages, and timestamps. They cover decoding, distance reporting, pressure
conversion and gating, startup, retry, and shutdown capture, recognition,
pressure settings, tank calibration and recovery, discharge and demand, refill
deadlines, simulated power cuts and history storage, both reserve forecasts,
sustained loss and confirmation age, conductivity and TDS, native API
diagnostics, and JSON trace responses. The
[offline comparison](water-system-monitor/rate-comparison.md) plots the reported
discharge alongside two experimental estimates. Physical wiring, actual sampling
cadence, and Home Assistant delivery require separate checks.

To validate and compile a private node deliberately, substitute the path to its
entry file in the following example. These commands leave the device alone.

```powershell
python -m esphome config local/esphome/water-monitor.yaml
python -m esphome compile local/esphome/water-monitor.yaml
```
