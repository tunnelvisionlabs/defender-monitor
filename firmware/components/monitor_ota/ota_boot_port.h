#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/* SDK/storage boundary. Boot reads do not change selection or protected NVS.
 * confirm changes only native otadata. reject must reboot even if marking the
 * candidate invalid fails; the retained RTC watchdog is the final backstop.
 */
typedef struct {
    bool pending, confirmed;
    char failed_elf[65]; /* Empty unless native metadata names an invalid image. */
} ota_boot_facts_t;
typedef struct {
    bool ready;
    uint64_t capture, display;
    int64_t capture_us, display_us;
} ota_health_sample_t;
esp_err_t ota_boot_port_facts(ota_boot_facts_t *facts);
void ota_boot_port_sample(ota_health_sample_t *sample);
esp_err_t ota_boot_port_confirm(void);
void ota_boot_port_release_watchdog(void);
void ota_boot_port_reject(void);

typedef struct {
    const char *state, *reason;
    char failed_elf[65];
    bool healthy;
} ota_boot_status_t;
void ota_boot_snapshot(ota_boot_status_t *status);
bool ota_boot_ready(void);
