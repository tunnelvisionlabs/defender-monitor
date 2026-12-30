#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "monitor_camera.h"
#include "monitor_image_region.h"

#define MONITOR_CALIBRATION_JSON_MAX 2048U
#define MONITOR_CALIBRATION_REPLY_BYTES 2560U
#define MONITOR_CALIBRATION_GEOMETRY_MAX 96U
#define MONITOR_CALIBRATION_PROFILE "xiao-esp32s3-sense-ov3660-round-display"

typedef struct {
    char geometry[MONITOR_CALIBRATION_GEOMETRY_MAX + 1];
    char device_identity[33];
    monitor_camera_controls_t camera;
    int image_controls[5]; /* Cached hmirror, vflip, brightness, contrast, saturation. */
    /* Native sensor boxes, in panel reading order. USB-down preview reflects X.
     * Rectangles are integer pixels, half-open, and pairwise disjoint. */
    monitor_panel_rect_t digits[3], status_led, water_quality_led;
    /* Optional per-bar quadrilaterals; clear presence bits remain unknown.
     * These are geometry, not segment illumination or recognized characters. */
    monitor_panel_segments_t digit_segments[3];
} monitor_calibration_profile_t;

typedef enum {
    MONITOR_CAL_STATUS, MONITOR_CAL_CAMERA, MONITOR_CAL_APPLY,
    MONITOR_CAL_ALIGN, MONITOR_CAL_SAVE, MONITOR_CAL_SAVED,
} monitor_calibration_command_t;

/* Initialize once on the camera-owner task before inspection/network tasks.
 * Opens only monitor_cal; never erases on error. Missing data is uncalibrated.
 * Compatible saved data is applied, but not active until a post-settling frame.
 */
void monitor_calibration_init(void);
/* Same owner, before acquiring each frame. Executes at most one queued command
 * with no live camera lease. The caller must continue this while offline. */
void monitor_calibration_step(void);
/* Same owner after acquisition. NULL does not renew confirmation or freshness. */
void monitor_calibration_observe(const monitor_camera_frame_t *frame);

/* Camera owner, after observe(), while holding that source lease. Copies the
 * validated active profile/revision only when boot and camera generation match
 * fresh pixels and no camera/profile mutation is pending. No I/O, allocation,
 * retained pointers, or partial output on false. Does not certify optical fit. */
bool monitor_calibration_for_frame(const monitor_camera_frame_t *frame,
                                    monitor_calibration_profile_t *profile,
                                    uint32_t *revision);

/* Task-context synchronous command, with one bounded pending operation shared
 * by USB/HTTPS. Input/output are borrowed only for this call; output is JSON.
 * Writes require expected_boot_id and expected_revision; SAVE also requires
 * expected_saved_revision. A caller timeout does not prove a running operation
 * was cancelled: inspect actual state before retrying. No automatic retries.
 * At most 8 seconds of waiting; native camera/flash I/O remains owner-task work.
 * Zero means output capacity is insufficient. Ordinary errors are JSON results.
 * Mutations require at least REPLY_BYTES of output before any side effect.
 */
size_t monitor_calibration_request(monitor_calibration_command_t command,
                                   const char *input, size_t length,
                                   char *output, size_t capacity);
/* HTTPS admission supplies the verified pairing revision, checked again before
 * queued work starts. Zero is reserved for the trusted physical USB caller;
 * never accept this value from a network request's JSON. In-flight sensor I/O
 * cannot be retroactively cancelled when pairing changes. */
size_t monitor_calibration_request_guarded(monitor_calibration_command_t command,
                                           const char *input, size_t length,
                                           char *output, size_t capacity,
                                           uint32_t access_revision);
/* Short thread-safe public summary only: no profile geometry or storage I/O.
 * Returns JSON for diagnostics, zero on insufficient output capacity. */
size_t monitor_calibration_summary(char *output, size_t capacity);

/** Thread-safe startup snapshot, no I/O or mutation. Saved compatible profiles
 * must have settled on a current frame. Absent, malformed, or incompatible
 * profiles may pass only as the existing explicit uncalibrated/error state;
 * their records remain untouched. Allocation and storage-open failures fail.
 */
bool monitor_calibration_boot_ready(void);

/* Bounded pure schema validation/encoding, shared with persistent readback.
 * Fixed 320x240 native RGB565; geometry tag is an explicit owner assertion,
 * not automatic detection of the physical mount or calibrated optical fit.
 * Exposure limit is probed for the pinned QVGA sensor profile. No I/O, retained
 * input pointers, or partial output profile on rejection. Reason is non-secret.
 * Encode requires a validated profile; zero means insufficient output capacity.
 */
bool monitor_calibration_profile_decode(const char *json, size_t length, int exposure_max,
                                        monitor_calibration_profile_t *profile,
                                        const char **reason);
size_t monitor_calibration_profile_encode(const monitor_calibration_profile_t *profile,
                                          char *output, size_t capacity);
