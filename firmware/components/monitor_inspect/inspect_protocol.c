#include "inspect_protocol.h"

#include <string.h>

static void put32(uint8_t *bytes, uint32_t value)
{
    for (size_t i = 0; i < 4; ++i) bytes[i] = (uint8_t)(value >> (8 * i));
}

static uint32_t get32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
           (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

uint32_t inspect_crc32(const uint8_t *bytes, size_t length)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < length; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1U) ? UINT32_C(0xedb88320) : 0U);
        }
    }
    return ~crc;
}

size_t inspect_encode(const inspect_packet_t *packet, uint8_t *wire, size_t capacity)
{
    if (packet == NULL || wire == NULL || packet->length > INSPECT_PAYLOAD_MAX ||
        capacity < INSPECT_WIRE_MAX) return 0;
    uint8_t raw[INSPECT_RAW_MAX];
    memcpy(raw, "DM17", 4);
    raw[4] = INSPECT_VERSION;
    raw[5] = packet->type;
    raw[6] = packet->operation;
    raw[7] = packet->status;
    put32(raw + 8, packet->request_id);
    raw[12] = (uint8_t)packet->length;
    raw[13] = (uint8_t)(packet->length >> 8);
    memcpy(raw + 14, packet->payload, packet->length);
    put32(raw + 14 + packet->length, inspect_crc32(raw, 14 + packet->length));
    const size_t length = packet->length + 18;
    size_t write = 1, code_index = 0;
    uint8_t code = 1;
    for (size_t i = 0; i < length; ++i) {
        if (raw[i] == 0) {
            wire[code_index] = code;
            code_index = write++;
            code = 1;
        } else {
            wire[write++] = raw[i];
            if (++code == 0xff) {
                wire[code_index] = code;
                code_index = write++;
                code = 1;
            }
        }
    }
    wire[code_index] = code;
    wire[write++] = 0;
    return write;
}

bool inspect_decode(const uint8_t *wire, size_t length, inspect_packet_t *packet)
{
    if (wire == NULL || packet == NULL || length == 0 || length >= INSPECT_WIRE_MAX) return false;
    uint8_t raw[INSPECT_RAW_MAX];
    size_t read = 0, write = 0;
    while (read < length) {
        uint8_t code = wire[read++];
        if (code == 0 || (size_t)(code - 1) > length - read ||
            (size_t)(code - 1) > sizeof(raw) - write) return false;
        for (unsigned i = 1; i < code; ++i) {
            if (wire[read] == 0) return false;
            raw[write++] = wire[read++];
        }
        if (code != 0xff && read < length) {
            if (write == sizeof(raw)) return false;
            raw[write++] = 0;
        }
    }
    if (write < 18 || memcmp(raw, "DM17", 4) != 0 || raw[4] != INSPECT_VERSION) return false;
    const size_t payload = (size_t)raw[12] | (size_t)raw[13] << 8;
    if (payload > INSPECT_PAYLOAD_MAX || write != payload + 18 ||
        get32(raw + write - 4) != inspect_crc32(raw, write - 4)) return false;
    packet->type = raw[5];
    packet->operation = raw[6];
    packet->status = raw[7];
    packet->request_id = get32(raw + 8);
    packet->length = payload;
    memcpy(packet->payload, raw + 14, payload);
    return true;
}
