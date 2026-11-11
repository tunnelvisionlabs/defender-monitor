#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define MONITOR_OTA_JSON_MAX 3072U
#define MONITOR_OTA_STATUS 0U
#define MONITOR_OTA_STAGE 1U
#define MONITOR_OTA_CANCEL 2U

/** Allocate one bounded PSRAM workspace and a native worker. Once per boot,
 * after camera/settings initialization. Failure does not stop local monitoring.
 * No flash write, download, boot selection, or restart occurs at initialization.
 */
esp_err_t monitor_ota_init(void);

/** Authenticated HTTPS owner only; access_revision must be the current saved
 * pairing. Borrow complete bounded JSON for the call; retain no input pointer.
 * STATUS has an empty body. Mutations bind identity, boot, and generation;
 * duplicate identical stage requests return their existing outcome, never retry.
 * Output is NUL-terminated JSON; length excludes NUL. Capacities below 1024
 * return zero without mutation. Validation rejection returns accepted:false.
 * Parsing/preflight may read flash; transfer/write work runs on the OTA task.
 * STAGE never selects a boot image or changes persistent configuration.
 */
size_t monitor_ota_request(unsigned command, const char *input, size_t length,
                           char *output, size_t capacity, uint32_t access_revision);

/** Public local display feedback, no credentials or source address. Copies at
 * most 24 characters plus NUL per output, with a short critical section only.
 * Alternates with ordinary network feedback every two seconds, preserving the
 * current address and connection state. False means idle or the network page.
 */
bool monitor_ota_display(char title[25], char detail[25]);
