#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

extern int64_t fake_recognition_now, fake_recognition_clock_step;
extern bool fake_recognition_allocation_failure;
extern unsigned fake_recognition_allocations;
extern size_t fake_recognition_bytes;
