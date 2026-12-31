#pragma once

#include "monitor_calibration.h"

#define MONITOR_RECOGNITION_JSON_BYTES 1536U
#define MONITOR_RECOGNITION_WORKSPACE_BYTES (320U * 240U)
#define MONITOR_RECOGNITION_RECOVERY_US INT64_C(500000)

typedef enum {
    MONITOR_PANEL_UNKNOWN, MONITOR_PANEL_OFF, MONITOR_PANEL_PRESSURE_FAULT,
} monitor_panel_state_t;

typedef enum {
    MONITOR_OBSERVATION_NO_SOURCE, MONITOR_OBSERVATION_FRESH,
    MONITOR_OBSERVATION_UNREADABLE, MONITOR_OBSERVATION_UNCALIBRATED,
    MONITOR_OBSERVATION_INVALID_CALIBRATION, MONITOR_OBSERVATION_INVALID_SOURCE,
    MONITOR_OBSERVATION_UNAVAILABLE, MONITOR_OBSERVATION_STALE,
    MONITOR_OBSERVATION_NO_MEMORY, MONITOR_OBSERVATION_CONFIRMING,
    MONITOR_OBSERVATION_INCOMPLETE_CALIBRATION,
} monitor_observation_validity_t;

/* A value owns no pixels or pointers. Times are monotonic microseconds in the
 * indicated boot session, never UTC. Sequence identifies an acquired frame,
 * not a change in pixel content. Age is -1 without a source. Historical data
 * is explicitly separate and cannot establish current validity or recovery. */
typedef struct {
    monitor_panel_state_t state;
    uint64_t sequence;
    int64_t source_us, window_start_us, age_us;
    uint32_t calibration_revision, camera_revision;
} monitor_panel_result_t;

typedef struct {
    uint8_t boot_id[MONITOR_CAMERA_BOOT_ID_BYTES];
    monitor_observation_validity_t validity;
    monitor_panel_result_t current, last_confirmed;
    uint8_t known[3], on[3], uncertain[3];
    bool pf_calibrated;
    uint64_t processed;
    uint64_t confirmed_off, confirmed_pf, degraded;
    int64_t last_process_us, max_process_us;
    size_t workspace_bytes;
} monitor_observation_t;

/* Initialize once on the camera owner, before readers start. Allocates one
 * fixed PSRAM classification map, not a retained image. Failure is explicit;
 * no retries, tasks, queues, flash, network, or rendering are introduced. */
void monitor_recognition_init(const uint8_t boot_id[MONITOR_CAMERA_BOOT_ID_BYTES]);

/* Serialized camera-owner task only, while the source lease is valid. Borrow
 * all inputs for this call only. profile must come from the validated active
 * calibration_for_frame snapshot and remain immutable for its revision.
 * NULL profile invalidates interpretation; NULL frame records capture failure.
 * Rebuilds geometry only on a calibration/control/session change. Per frame,
 * scans at most 76,800 pixels, retains no frames, and never performs I/O.
 * PF is immediate from a complete identifiable code; OFF needs >=3 consecutive
 * qualifying acquisitions spanning 500 ms, with gaps <=MAX_AGE_US. Blank,
 * partial, missing, replayed, stale, or mismatched evidence cannot recover a
 * fault or renew it as current. Unknown bar positions are never assumed dark.
 * Each nonblank character requires all seven calibrated bar positions, so O
 * cannot be mistaken for 8 and F cannot be mistaken for E through missing data.
 */
void monitor_recognition_observe(const monitor_camera_frame_t *frame,
                                  const monitor_calibration_profile_t *profile,
                                  uint32_t calibration_revision);

/* Any task, not ISR. Short synchronized copy; age/expiry is evaluated at read
 * time even if the producer has stopped. No acquisition or freshness renewal.
 * Expired/invalid observations expose UNKNOWN current state. last_confirmed
 * remains historical within that boot, including its original source/window.
 */
void monitor_recognition_get(monitor_observation_t *observation);

/* Same snapshot as get(), JSON protocol 1 for explicit inspection. Zero on
 * NULL/insufficient capacity, no partial successful reply. No private geometry,
 * persistent identity, subtype, TDS, or independent LED reading is returned. */
size_t monitor_recognition_json(char *output, size_t capacity);
