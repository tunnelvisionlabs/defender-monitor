#pragma once
#include "monitor_camera.h"
extern int64_t fake_inspection_now, fake_inspection_age;
extern bool fake_inspection_publish, fake_inspection_malformed;
extern uint32_t fake_inspection_revision;
extern void (*fake_inspection_wait_hook)(void);
extern unsigned fake_inspection_calibration_calls;
extern unsigned fake_inspection_ota_calls;
extern bool fake_inspection_mutations_allowed;
extern unsigned fake_upload_begins, fake_upload_writes, fake_upload_aborts;
extern size_t fake_upload_bytes;
extern bool fake_upload_reject, fake_upload_backpressure;
extern size_t fake_inspection_calibration_length;
extern uint8_t fake_inspection_calibration_input[3072];
void fake_inspection_reset(void);
