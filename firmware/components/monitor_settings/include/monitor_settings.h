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
