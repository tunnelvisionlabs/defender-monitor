#pragma once
#include "monitor_camera.h"
extern int64_t fake_inspection_now, fake_inspection_age;
extern bool fake_inspection_publish, fake_inspection_malformed;
extern uint32_t fake_inspection_revision;
extern void (*fake_inspection_wait_hook)(void);
void fake_inspection_reset(void);
