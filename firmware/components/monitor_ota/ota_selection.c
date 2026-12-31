#include "ota_selection.h"
#include <stdint.h>
#include <stdio.h>
#include "mbedtls/sha256.h"

bool ota_selection_fingerprint(const esp_ota_select_entry_t entries[2], int active, char output[65])
{
    if (output == NULL) return false;
    output[0] = 0;
    if (entries == NULL || active < -1 || active > 1) return false;
    if (active == -1) {
        const uint8_t *bytes = (const uint8_t *)entries;
        for (size_t i = 0; i < 2 * sizeof(*entries); ++i) if (bytes[i] != 0xff) return false;
    }
    const uint8_t index = active < 0 ? 0xff : (uint8_t)active;
    const esp_ota_select_entry_t *entry = &entries[active < 0 ? 0 : active];
    uint8_t digest[32];
    mbedtls_sha256_context hash;
    mbedtls_sha256_init(&hash);
    const bool valid = mbedtls_sha256_starts(&hash, 0) == 0 &&
        mbedtls_sha256_update(&hash, &index, sizeof(index)) == 0 &&
        mbedtls_sha256_update(&hash, (const uint8_t *)entry, sizeof(*entry)) == 0 &&
        mbedtls_sha256_finish(&hash, digest) == 0;
    mbedtls_sha256_free(&hash);
    if (valid) for (size_t i = 0; i < sizeof(digest); ++i) snprintf(output + 2 * i, 3, "%02x", digest[i]);
    return valid;
}
