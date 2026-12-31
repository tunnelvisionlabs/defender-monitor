#include "settings_transfer.h"
#include "inspect_protocol.h"
#include <string.h>

static uint32_t little(const uint8_t *data)
{
    return (uint32_t)data[0] | (uint32_t)data[1] << 8 | (uint32_t)data[2] << 16 | (uint32_t)data[3] << 24;
}

void settings_transfer_clear(settings_transfer_t *transfer)
{
    /* Volatile prevents optimizing away clearing credentials after use. */
    volatile uint8_t *bytes = (volatile uint8_t *)transfer;
    for (size_t i = 0; i < sizeof(*transfer); ++i) bytes[i] = 0;
}

void settings_transfer_expire(settings_transfer_t *transfer, int64_t now_us)
{
    if (transfer->expected != 0 && now_us >= transfer->deadline_us) settings_transfer_clear(transfer);
}

bool settings_transfer_begin(settings_transfer_t *transfer, const uint8_t *data, size_t length, int64_t now_us)
{
    settings_transfer_clear(transfer);
    if (length != 9 || data[0] < 1 || data[0] > 3 || little(data + 1) == 0 ||
        little(data + 1) > MONITOR_SETTINGS_MAX || now_us < 0) return false;
    transfer->kind = data[0];
    transfer->expected = little(data + 1);
    transfer->crc = little(data + 5);
    transfer->deadline_us = now_us + INT64_C(30000000);
    return true;
}

bool settings_transfer_chunk(settings_transfer_t *transfer, const uint8_t *data, size_t length, int64_t now_us)
{
    settings_transfer_expire(transfer, now_us);
    if (length <= 4 || length > 1028 || transfer->expected == 0 ||
        little(data) != transfer->used || length - 4 > transfer->expected - transfer->used) {
        settings_transfer_clear(transfer);
        return false;
    }
    memcpy(transfer->bytes + transfer->used, data + 4, length - 4);
    transfer->used += length - 4;
    return true;
}

bool settings_transfer_finish(settings_transfer_t *transfer, int64_t now_us)
{
    settings_transfer_expire(transfer, now_us);
    if (transfer->expected == 0 || transfer->used != transfer->expected ||
        inspect_crc32((const uint8_t *)transfer->bytes, transfer->used) != transfer->crc) {
        settings_transfer_clear(transfer);
        return false;
    }
    return true;
}
