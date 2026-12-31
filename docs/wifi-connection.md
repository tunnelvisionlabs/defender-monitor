# Independent Wi-Fi

`monitor_wifi` applies confirmed saved Wi-Fi settings on its own task,
independent of capture, preview, USB, MQTT, and Home Assistant. It uses native
ESP-IDF station events and DHCP/IPv4. It starts no AP, MQTT client, or mDNS.
[Authenticated inspection](wifi-inspection.md) owns its separate HTTPS
lifecycle. Attach the supplied antenna. The baseline is 2.4 GHz WPA2/WPA3
Personal; open, WPA-only, and enterprise networks are unsupported.

Use [USB setup](device-setup.md) to correct settings offline. Saving, applying a
revision, and obtaining an address are distinct outcomes. A replacement stops
the station, waits for its stop event, and applies the latest coherent snapshot.
Identity, pairing, calibration, and broker records remain independent. Native
credentials stay in RAM; `monitor_cfg` is their configured persistent store.
System NVS initializes for PHY/system use without erase fallback. Native Wi-Fi
logs are suppressed in favor of redacted public stages.

For recovery trials, `wifi --save-settings-file local/wifi.json` optionally
saves entered credentials to a new private file before provisioning. Existing
files are never overwritten. Use `--settings-file local/wifi.json wifi` to
correct the device without credentials in arguments/readback. Omit export when
unwanted. The USB `reconnect` command requests a native station disconnect/retry
with the same settings and no NVS write; its response acknowledges acceptance
only.

USB `inspect` reports `network.state`, stage, address, saved/applied revisions,
attempts, retry delay, SDK error, and disconnect reason. States are
`setup_needed`, `connecting`, `connected`, and `failure`. An address must follow
the current association. Disconnect, address loss, station stop,
reconfiguration, and event overflow clear it. Routing does not establish
authenticated identity, service availability, or observation health. The Round
Display shows state and an address/actionable stage above the complete preview.
Network updates never renew source freshness; orientation, color bars, frame
number, and age are preserved.

The owner processes an eight-event ring every 200 ms; SDK callbacks only copy
bounded metadata. Start/stop deadlines are five seconds; association and DHCP
each allow twenty seconds. Retries wait 1, 2, 4, 8, 16, then at most 30 seconds.
Attempts may continue indefinitely at that bounded rate; connection resets
backoff. These are configured limits, not notification-latency measurements.
Native synchronous calls run outside capture/display tasks. Stop failure/timeout
requires restart rather than applying over an unconfirmed radio.

All 85 native scenarios and 74 tooling tests pass. Eighteen native scenarios
exercise the production Wi-Fi controller at the station boundary. Windows
initially blocked new executables; normal rebuild/retry allowed ordinary test
execution without security-policy changes. The pinned SDK firmware compiles.

The desk trial passed with the supplied antenna attached and computer USB power:
Wi-Fi-only connection, bad-credential correction over USB, and recovery from a
controlled native station disconnect. The AP was not stopped or reconfigured.
Capture/display advanced throughout. At least 29,039 free internal bytes were
observed: a sample minimum, not a worst-case reserve or proof TLS fits.
Subsequent [HTTPS work](wifi-inspection.md) budgets and measures its additional
internal/PSRAM use separately.

The owner-confirmed five-second USB power interruption passed: a new session
reloaded settings, reconnected, and advanced camera/display counters during the
30-second observation. The owner then confirmed at least 60 seconds of
standalone operation beside the Defender: connected throughout with an address,
updating preview, and readable text. Power was a generic USB-C supply; its
output rating is unknown. This location result is owner-observed, not
authenticated remote inspection. Trials compare saved identity, pairing, and
broker metadata. Raw status, addresses, credentials, and owner trust stay in
ignored `local/` storage.
