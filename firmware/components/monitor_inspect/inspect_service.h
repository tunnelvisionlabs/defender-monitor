#pragma once
#include "inspect_protocol.h"
#include "monitor_camera.h"

/* One serialized callback stream per caller. Scratch belongs to that caller,
 * remains valid for the call, and is never retained. The sink must copy/send
 * each borrowed packet before returning; false aborts and releases the snapshot.
 */
typedef bool (*inspect_sink_t)(void *context, uint8_t type, uint8_t operation,
                               uint8_t status, uint32_t id, const void *data, size_t length);
esp_err_t inspect_service_init(void);
void inspect_service_publish(const monitor_camera_frame_t *frame);
void inspect_service_status(monitor_camera_status_t *capture, monitor_camera_settings_t *settings,
                             esp_err_t *settings_error);
void inspect_service_respond(uint8_t operation, uint32_t id, inspect_sink_t sink,
                             void *context, uint8_t scratch[INSPECT_PAYLOAD_MAX]);
/* Authenticated network or trusted USB caller only. False means unsupported
 * operation. Complete bounded payload is parsed before the borrowed scratch is
 * reused for the reply; no partial upload or caller pointer is retained. */
bool inspect_service_calibration(uint8_t operation, uint32_t id,
                                  const uint8_t *input, size_t length,
                                  inspect_sink_t sink, void *context,
                                  uint8_t scratch[INSPECT_PAYLOAD_MAX], uint32_t access_revision);
/* Native SDK facts, serialized by the shared response path. Zero means no fit. */
size_t inspect_device_info(char *output, size_t capacity);
void inspect_hex_boot(char output[33], const uint8_t boot_id[16]);
