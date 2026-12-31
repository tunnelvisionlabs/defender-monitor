#pragma once

#include "esp_err.h"
#include "monitor_camera.h"

/** Initialize once from the camera-owner task. Allocates one fixed raw-frame
 * copy in PSRAM, bounded diagnostics and USB buffers, then starts a service
 * task. Owns native USB Serial/JTAG; normal ESP logs become separate protocol
 * records. No network, settings, calibration, or persistent identity is loaded.
 * Failure leaves inspection unavailable; capture/preview may continue.
 */
esp_err_t monitor_inspect_init(void);

/** Camera-owner task only, after each acquisition attempt, including failures.
 * Copies status/settings; copies raw image bytes only for one pending request.
 * No raw lease pointer survives. Never waits for USB/computer; no image queue.
 * Call while frame is borrowed, or pass NULL on failure. Initialization must
 * precede use; calls before successful initialization are ignored.
 */
void monitor_inspect_publish(const monitor_camera_frame_t *frame);

/** Start HTTPS lifecycle after successful common/USB initialization. Uses saved
 * pairing/trust and Wi-Fi, without MQTT or a runtime computer helper. No device
 * provisioning or camera control changes. Errors remain visible over USB.
 */
esp_err_t monitor_inspect_network_init(void);
