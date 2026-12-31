#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define INSPECT_VERSION 1U
#define INSPECT_PAYLOAD_MAX 3072U
#define INSPECT_RAW_MAX (INSPECT_PAYLOAD_MAX + 18U)
#define INSPECT_WIRE_MAX (INSPECT_RAW_MAX + INSPECT_RAW_MAX / 254U + 2U)
#define INSPECT_REQUEST 1U
#define INSPECT_RESPONSE 2U
#define INSPECT_DATA 3U
#define INSPECT_END 4U
#define INSPECT_LOG 5U
#define INSPECT_INFO 1U
#define INSPECT_IMAGE 2U
#define INSPECT_SETTINGS 3U
#define INSPECT_IDENTITY 4U
#define INSPECT_SETTINGS_BEGIN 5U
#define INSPECT_SETTINGS_CHUNK 6U
#define INSPECT_SETTINGS_COMMIT 7U
#define INSPECT_RECONNECT 8U
#define INSPECT_CAL_STATUS 9U
#define INSPECT_CAL_CAMERA 10U
#define INSPECT_CAL_APPLY 11U
#define INSPECT_CAL_ALIGN 12U
#define INSPECT_CAL_SAVE 13U
#define INSPECT_CAL_SAVED 14U
#define INSPECT_OTA_STATUS 15U
#define INSPECT_OTA_STAGE 16U
#define INSPECT_OTA_CANCEL 17U
#define INSPECT_OTA_ACTIVATE 18U
#define INSPECT_OTA_STAGE_UPLOAD 19U
#define INSPECT_OBSERVATION 20U
#define INSPECT_OK 0U
#define INSPECT_BAD_REQUEST 1U
#define INSPECT_BUSY 2U
#define INSPECT_NOT_READY 3U
#define INSPECT_TIMEOUT 4U

typedef struct {
    uint8_t type;
    uint8_t operation;
    uint8_t status;
    uint32_t request_id;
    size_t length;
    uint8_t payload[INSPECT_PAYLOAD_MAX];
} inspect_packet_t;

/** Pure bounded codec. COBS frames end with zero. Encode includes that zero;
 * decode accepts bytes before it. Callers own all memory; no allocation/I/O.
 * Zero length / false means invalid input, version, CRC, shape, or capacity.
 * Packets contain little-endian IDs/length and IEEE CRC-32 of header+payload.
 */
size_t inspect_encode(const inspect_packet_t *packet, uint8_t *wire, size_t capacity);
bool inspect_decode(const uint8_t *wire, size_t length, inspect_packet_t *packet);
uint32_t inspect_crc32(const uint8_t *bytes, size_t length);
