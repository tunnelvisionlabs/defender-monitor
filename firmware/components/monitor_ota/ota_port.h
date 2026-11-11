#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define OTA_CHUNK 4096U
#define OTA_MAX_IMAGE (3U * 1024U * 1024U)
#define OTA_DEADLINE_US INT64_C(180000000)

/* Native SDK boundaries, synchronous on the OTA worker except identity/facts.
 * Never retain caller buffers after return. start/open/begin pair with cleanup;
 * finish consumes the writer even on failure. select alone changes the native
 * boot selection after staging/readback validation; it never writes app bytes.
 */
typedef struct {
    uint32_t running, target, target_size;
    bool safe;
    char table_sha256[65], bootloader_sha256[65], selection_sha256[65];
} ota_facts_t;
void ota_port_identity(char logical[33], char boot[33], char elf[65]);
esp_err_t ota_port_facts(uint32_t bootloader_size, ota_facts_t *facts);
esp_err_t ota_port_start(void);
void ota_port_wake(void);
bool ota_port_online(void);
unsigned ota_port_stack_free(void);
esp_err_t ota_port_open(const char *url, const char *certificate, const char *server_name,
                         const char *token, int64_t utc_s, size_t size);
int ota_port_read(uint8_t *output, size_t capacity, unsigned timeout_ms);
void ota_port_close(void);
esp_err_t ota_port_begin(uint32_t address);
esp_err_t ota_port_write(const uint8_t *bytes, size_t length);
esp_err_t ota_port_finish(void);
void ota_port_abort(void);
esp_err_t ota_port_readback(uint32_t address, size_t offset, uint8_t *bytes, size_t length);
void ota_port_yield(void);
esp_err_t ota_port_select(uint32_t address);
/* One-second response grace, then reboot unconditionally; no peer ACK needed. */
void ota_port_restart(void);
/* One worker call consumes at most one accepted queued request. */
void monitor_ota_step(void);
