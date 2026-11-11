#pragma once
#include <stdbool.h>
#include "esp_err.h"
#include "monitor_image_region.h"

extern bool fake_calibration_schedule, fake_calibration_frames;
extern esp_err_t fake_calibration_init_error, fake_calibration_write_error, fake_calibration_commit_error;
extern unsigned fake_calibration_writes;
extern monitor_panel_segments_t fake_calibration_alignment_segments;
extern bool fake_calibration_revoke_before_step;
extern void (*fake_calibration_after_step)(void);
extern void (*fake_calibration_before_step)(void);
void fake_calibration_seed(const char *json);
const char *fake_calibration_stored(void);
void fake_calibration_pump(unsigned count);
