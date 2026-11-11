#pragma once
#include "monitor_calibration.h"
#include "cJSON.h"

/* Strict parsing helpers; no mutation/I/O and no retained JSON children. */
cJSON *calibration_json_parse(const char *input, size_t length);
bool calibration_keys(const cJSON *object, const char *const *keys, unsigned count);
bool calibration_integer(const cJSON *number, int minimum, int maximum, int *value);
bool calibration_controls(const cJSON *object, int maximum, monitor_camera_controls_t *controls);
bool calibration_profile_object(const cJSON *root, int maximum,
                                 monitor_calibration_profile_t *profile, const char **reason);
