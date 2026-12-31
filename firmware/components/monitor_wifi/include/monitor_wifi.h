#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum { MONITOR_WIFI_SETUP, MONITOR_WIFI_CONNECTING, MONITOR_WIFI_CONNECTED, MONITOR_WIFI_FAILURE } monitor_wifi_state_t;
typedef struct {
    monitor_wifi_state_t state;
    const char *stage; /* Static redacted diagnostic: no SSID/password/AP identity. */
    char address[16]; /* IPv4 routing information; empty when disconnected. */
    uint32_t saved_revision, applied_revision, attempts;
    uint32_t retry_in_ms;
    esp_err_t error;
    unsigned disconnect_reason; /* Native SDK reason, zero when no disconnect observed. */
} monitor_wifi_status_t;

/** Once, from the network owner, before step. Initializes native station resources;
 * no credential writes, AP mode, MQTT, or inspection server. Failure is reported
 * through status; camera/display/USB remain independently usable.
 */
esp_err_t monitor_wifi_init(void);

/** Same owner task every 200 ms. Non-waiting event/deadline processing around
 * native station calls. Finite start/stop/association/DHCP deadlines and capped
 * reconnect backoff; no camera/storage/HTTP work. Settings are copied coherently.
 */
void monitor_wifi_step(void);

/** Thread-safe task-context snapshot, no I/O. Status does not prove observation
 * freshness or an authenticated endpoint. NULL output is ignored.
 */
void monitor_wifi_get_status(monitor_wifi_status_t *output);
size_t monitor_wifi_status_json(char *output, size_t capacity);

/** Local USB service request: reconnect with the same saved settings. Nonblocking
 * and thread-safe; no NVS write. Acceptance does not confirm network recovery.
 */
void monitor_wifi_request_reconnect(void);
