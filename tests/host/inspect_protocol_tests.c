#include <stdio.h>
#include <string.h>
#include "inspect_protocol.h"

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "check failed at line %d: %s\n", __LINE__, #condition); return 1; \
} } while (0)

int main(void)
{
    static const uint8_t golden[] = {
        0x08, 0x44, 0x4d, 0x31, 0x37, 0x01, 0x01, 0x01, 0x05, 0x04,
        0x03, 0x02, 0x01, 0x01, 0x05, 0x95, 0x31, 0x3b, 0xbe, 0x00,
    };
    inspect_packet_t packet = {.type = INSPECT_REQUEST, .operation = INSPECT_INFO,
                                .request_id = UINT32_C(0x01020304)};
    inspect_packet_t decoded;
    uint8_t wire[INSPECT_WIRE_MAX];
    CHECK(inspect_crc32((const uint8_t *)"123456789", 9) == UINT32_C(0xcbf43926));
    CHECK(inspect_encode(&packet, wire, sizeof(wire)) == sizeof(golden));
    CHECK(memcmp(wire, golden, sizeof(golden)) == 0);
    CHECK(inspect_decode(golden, sizeof(golden) - 1, &decoded));
    CHECK(decoded.request_id == packet.request_id && decoded.operation == INSPECT_INFO);
    CHECK(decoded.type == INSPECT_REQUEST && decoded.status == INSPECT_OK && decoded.length == 0);
    CHECK(!inspect_decode(golden, sizeof(golden) - 2, &decoded));
    wire[sizeof(golden) - 2] ^= 1;
    CHECK(!inspect_decode(wire, sizeof(golden) - 1, &decoded));
    CHECK(inspect_encode(&packet, wire, 1) == 0);
    CHECK(!inspect_decode(NULL, 1, &decoded));
    CHECK(!inspect_decode(wire, sizeof(wire), &decoded));
    CHECK(!inspect_decode(golden, sizeof(golden) - 1, NULL));
    packet.type = INSPECT_DATA;
    packet.operation = INSPECT_IMAGE;
    packet.length = INSPECT_PAYLOAD_MAX;
    for (size_t i = 0; i < packet.length; ++i) packet.payload[i] = (uint8_t)i;
    size_t length = inspect_encode(&packet, wire, sizeof(wire));
    CHECK(length > packet.length && length <= sizeof(wire));
    CHECK(inspect_decode(wire, length - 1, &decoded));
    CHECK(decoded.length == packet.length && memcmp(decoded.payload, packet.payload, packet.length) == 0);
    memset(packet.payload, 0, packet.length);
    length = inspect_encode(&packet, wire, sizeof(wire));
    CHECK(inspect_decode(wire, length - 1, &decoded));
    CHECK(decoded.length == packet.length && memcmp(decoded.payload, packet.payload, packet.length) == 0);
    packet.length = INSPECT_PAYLOAD_MAX + 1;
    CHECK(inspect_encode(&packet, wire, sizeof(wire)) == 0);
    puts("inspection codec vectors, limits, truncation, and corruption passed");
    return 0;
}
