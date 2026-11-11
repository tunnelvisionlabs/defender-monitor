#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define MONITOR_OTA_JSON_MAX 3072U
#define MONITOR_OTA_STATUS 0U
#define MONITOR_OTA_STAGE 1U
#define MONITOR_OTA_CANCEL 2U
#define MONITOR_OTA_ACTIVATE 3U

/** First app_main action. Leaves the bootloader's independent RTC watchdog
 * armed until local startup health passes. No network is required. Call health
 * step from the capture owner each iteration, after frame release, with true
 * only when local services/tasks initialized successfully. Requires two seconds
 * of fresh advancing capture/display and network/OTA owner progress; a pending
 * candidate is rejected after 30 seconds. The retained 60-second boot watchdog
 * covers blocked initialization/health calls, including before app_main.
 */
void monitor_ota_boot_begin(void);
void monitor_ota_health_step(bool services_ready);
/** Owner-loop liveness only, never evidence of network connectivity. */
void monitor_ota_network_progress(void);
/** HTTPS owner: false before blocking start/stop and on listener failure; true
 * only for ready or explicit offline/unpaired waiting. No connectivity proof. */
void monitor_ota_inspection_progress(bool ready);
void monitor_ota_worker_progress(void);
/** False until local health passes; transport owners reject persistent settings
 * and calibration mutations during startup, preserving rollback compatibility. */
bool monitor_ota_mutations_allowed(void);

/** Allocate one bounded PSRAM workspace and a native worker. Once per boot,
 * after camera/settings initialization. Failure does not stop local monitoring.
 * No flash write, download, boot selection, or restart occurs at initialization.
 */
esp_err_t monitor_ota_init(void);

/** Authenticated HTTPS owner only; access_revision must be the current saved
 * pairing. Borrow complete bounded JSON for the call; retain no input pointer.
 * STATUS has an empty body. Mutations bind identity, boot, and generation;
 * duplicate identical stage requests return their existing outcome, never retry.
 * Output is NUL-terminated JSON; length excludes NUL. Capacities below 1536
 * return zero without mutation. Validation rejection returns accepted:false.
 * Parsing/preflight may read flash; transfer/write work runs on the OTA task.
 * STAGE never selects a boot image or changes persistent configuration.
 * ACTIVATE requires the staged request ID, candidate ELF, identity, boot, and
 * generation; revalidates flash/compatibility, selects via ESP-IDF, then restarts
 * after a bounded response grace. A lost reply is not a confirmed installation.
 */
size_t monitor_ota_request(unsigned command, const char *input, size_t length,
                           char *output, size_t capacity, uint32_t access_revision);

/** Public local display feedback, no credentials or source address. Copies at
 * most 24 characters plus NUL per output, with a short critical section only.
 * Alternates with ordinary network feedback every two seconds, preserving the
 * current address and connection state. False selects the ordinary network page.
 */
bool monitor_ota_display(char title[25], char detail[25]);
