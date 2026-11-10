#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "monitor_settings.h"

/* One fixed upload, USB-task-owned. A new begin explicitly replaces an incomplete
 * upload. Every other invalid/expired sequence discards it. No flash side effects
 * until the caller receives a complete CRC-checked record from finish. */
typedef struct {
    char bytes[MONITOR_SETTINGS_MAX + 1];
    size_t expected, used;
    uint32_t crc;
    unsigned kind;
    int64_t deadline_us;
} settings_transfer_t;
void settings_transfer_clear(settings_transfer_t *transfer);
bool settings_transfer_begin(settings_transfer_t *transfer, const uint8_t *data, size_t length, int64_t now_us);
bool settings_transfer_chunk(settings_transfer_t *transfer, const uint8_t *data, size_t length, int64_t now_us);
bool settings_transfer_finish(settings_transfer_t *transfer, int64_t now_us);
void settings_transfer_expire(settings_transfer_t *transfer, int64_t now_us);
