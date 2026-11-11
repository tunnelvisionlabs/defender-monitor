#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define MONITOR_SETTINGS_MAX 8192U
#define MONITOR_SETTINGS_WIFI 1U
#define MONITOR_SETTINGS_BROKER 2U
#define MONITOR_SETTINGS_PAIRING 3U

/** Initialize the declared NVS partitions once, without erase fallback.
 * Call before USB service starts. Errors remain visible through status; local
 * capture/display must continue. All other calls belong to the USB task today.
 */
void monitor_settings_init(void);

/** Explicit first setup creates identity only when its record is absent.
 * Existing, corrupt, or unsupported identities are never replaced. May block
 * on SDK flash I/O. No calibration partition is opened by this component.
 */
esp_err_t monitor_settings_bootstrap(void);

/** Replace one record using {version:1,expected_revision:N,value:...}.
 * Input is bounded UTF-8 JSON without embedded NUL, borrowed for this call.
 * Wi-Fi/broker value may be null; pairing requires an explicit full replacement.
 * Rejection never writes. A storage failure is unconfirmed, not a successful
 * save; read back after restart before retrying. Returns redacted JSON containing
 * accepted/saved/applied and revision, or zero if output capacity is too small.
 * Applied is false until a real network/inspection consumer reports otherwise.
 */
size_t monitor_settings_save(unsigned kind, const char *json, size_t length,
                             char *result, size_t capacity);

/** Redacted public metadata only; no SSID, endpoint, password, private key,
 * token, or digest of secret-bearing records. Output is NUL-terminated JSON;
 * zero indicates insufficient capacity. Certificate fingerprint is public.
 */
size_t monitor_settings_status(char *output, size_t capacity);

typedef struct {
    bool valid; /* Missing configuration is valid/unconfigured; corrupt data is not. */
    bool configured;
    uint32_t revision; /* Last confirmed saved Wi-Fi record, independent of pairing/broker. */
    char ssid[33];
    char password[65];
} monitor_wifi_settings_t;

/** Thread-safe bounded copy for the network owner. No storage I/O, allocation,
 * or SDK Wi-Fi call. Copy credentials only to the network task; never log them.
 * Unconfirmed writes preserve the last confirmed snapshot until restart.
 */
void monitor_settings_get_wifi(monitor_wifi_settings_t *output);

typedef struct {
    uint32_t revision;
    esp_err_t error; /* NOT_FOUND means unpaired; other errors are not defaults. */
    char logical_id[33], server_name[65];
    char certificate[2049], private_key[1025], access_token[65];
} monitor_inspection_access_t;

/** Coherent saved-access copy for the HTTPS owner. Never expose returned key or
 * token through diagnostics. May wait up to 100 ms for the short cache mutex;
 * performs no NVS I/O and retains no caller pointer. ESP_OK means copy obtained;
 * inspect output.error separately. Failed saves preserve the confirmed cache.
 */
esp_err_t monitor_settings_get_access(monitor_inspection_access_t *output);
/** Small thread-safe public metadata snapshots. Zero revision means unpaired.
 * A changed revision invalidates old credentials immediately, before restart
 * of the HTTPS listener. Identity is empty before explicit first setup.
 */
uint32_t monitor_settings_access_revision(void);
void monitor_settings_get_identity(char output[33]);

/** Startup owner only, before settings mutations are admitted. True when all
 * protected records loaded successfully or are explicitly absent for setup.
 * No I/O, repair, identity creation, or credential copy. Corrupt/incompatible
 * records and allocation/storage errors cannot pass startup health.
 */
bool monitor_settings_boot_ready(void);
