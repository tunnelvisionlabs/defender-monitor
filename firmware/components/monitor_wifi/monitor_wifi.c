#include "monitor_wifi.h"
#include "wifi_port.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

#define EVENT_CAPACITY 8U
typedef enum { OFF, STARTING, ASSOCIATING, ADDRESSING, UP, BACKOFF, STOPPING, FAILED } phase_t;
static phase_t s_phase;
static bool s_initialized;
static esp_err_t s_init_error;
static monitor_wifi_status_t s_status = { .state = MONITOR_WIFI_FAILURE, .stage = "not_started" };
static monitor_wifi_status_t s_work;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static wifi_port_event_t s_events[EVENT_CAPACITY];
static unsigned s_head, s_count;
static bool s_overflow;
static int64_t s_deadline;
static uint32_t s_backoff_ms = 1000;
static bool s_radio_started;
static uint32_t s_selected_revision = UINT32_MAX;
static const char *s_stop_reason;
static esp_err_t s_stop_error;
static bool s_reconnect_requested;

void monitor_wifi_request_reconnect(void)
{
    portENTER_CRITICAL(&s_lock);
    s_reconnect_requested = true;
    portEXIT_CRITICAL(&s_lock);
}

static void event_received(const wifi_port_event_t *event)
{
    portENTER_CRITICAL(&s_lock);
    if (s_count == EVENT_CAPACITY) s_overflow = true;
    else { s_events[(s_head + s_count) % EVENT_CAPACITY] = *event; ++s_count; }
    portEXIT_CRITICAL(&s_lock);
}

static void publish(void)
{
    portENTER_CRITICAL(&s_lock);
    s_status = s_work;
    portEXIT_CRITICAL(&s_lock);
}

void monitor_wifi_get_status(monitor_wifi_status_t *output)
{
    if (output == NULL) return;
    portENTER_CRITICAL(&s_lock);
    *output = s_status;
    portEXIT_CRITICAL(&s_lock);
}

esp_err_t monitor_wifi_init(void)
{
    if (s_initialized) return ESP_ERR_INVALID_STATE;
    s_initialized = true;
    s_work = s_status;
    s_init_error = wifi_port_init(event_received);
    if (s_init_error != ESP_OK) {
        s_phase = FAILED;
        s_work.state = MONITOR_WIFI_FAILURE;
        s_work.stage = "driver_init_failed";
        s_work.error = s_init_error;
    }
    publish();
    return s_init_error;
}

static void failure(const char *stage, esp_err_t error, unsigned reason, int64_t now)
{
    s_phase = BACKOFF;
    s_work.state = MONITOR_WIFI_FAILURE;
    s_work.stage = stage;
    s_work.error = error;
    s_work.disconnect_reason = reason;
    s_work.address[0] = 0;
    s_deadline = now + (int64_t)s_backoff_ms * 1000;
    s_backoff_ms = s_backoff_ms >= 16000 ? 30000 : s_backoff_ms * 2;
}

static void connect_station(int64_t now)
{
    s_work.state = MONITOR_WIFI_CONNECTING;
    s_work.stage = "associating";
    s_work.address[0] = 0;
    s_work.error = ESP_OK;
    s_work.disconnect_reason = 0;
    s_phase = ASSOCIATING;
    s_deadline = now + INT64_C(20000000);
    if (s_work.attempts != UINT32_MAX) ++s_work.attempts;
    const esp_err_t error = wifi_port_connect();
    if (error != ESP_OK) failure("connect_failed", error, 0, now);
}

static void stop_station(int64_t now, const char *reason, esp_err_t cause)
{
    s_stop_reason = reason;
    s_stop_error = cause;
    s_phase = STOPPING;
    s_work.state = reason == NULL ? MONITOR_WIFI_CONNECTING : MONITOR_WIFI_FAILURE;
    s_work.stage = reason == NULL ? "applying_settings" : reason;
    s_work.error = cause;
    s_work.address[0] = 0;
    s_work.retry_in_ms = 0;
    s_deadline = now + INT64_C(5000000);
    const esp_err_t error = wifi_port_stop();
    if (error != ESP_OK) {
        s_phase = FAILED;
        s_work.state = MONITOR_WIFI_FAILURE;
        s_work.stage = "stop_failed";
        s_work.error = error;
    }
}

void monitor_wifi_step(void)
{
    if (!s_initialized) return;
    const int64_t now = esp_timer_get_time();
    monitor_wifi_settings_t settings;
    monitor_settings_get_wifi(&settings);
    s_work.saved_revision = settings.revision;
    if (s_init_error != ESP_OK || s_phase == FAILED) { publish(); return; }
    if (s_phase != STOPPING && s_radio_started &&
        (!settings.valid || !settings.configured || settings.revision != s_work.applied_revision)) stop_station(now, NULL, ESP_OK);
    portENTER_CRITICAL(&s_lock);
    const bool reconnect = s_reconnect_requested;
    s_reconnect_requested = false;
    portEXIT_CRITICAL(&s_lock);
    if (reconnect && (s_phase == UP || s_phase == ADDRESSING || s_phase == ASSOCIATING)) {
        const esp_err_t error = wifi_port_disconnect();
        if (error == ESP_OK) failure("reconnect_requested", ESP_OK, 0, now);
        else stop_station(now, "disconnect_failed", error);
    }

    bool overflow;
    portENTER_CRITICAL(&s_lock);
    overflow = s_overflow;
    s_overflow = false;
    portEXIT_CRITICAL(&s_lock);
    if (overflow) {
        portENTER_CRITICAL(&s_lock);
        s_count = 0; s_head = 0;
        portEXIT_CRITICAL(&s_lock);
        /* Lost events invalidate connection knowledge. A failed safe stop needs
         * restart, rather than assuming another queued event restores certainty. */
        if (s_radio_started && s_phase != STOPPING) stop_station(now, "event_overflow", ESP_ERR_INVALID_RESPONSE);
        s_work.error = ESP_ERR_INVALID_RESPONSE;
        s_work.stage = "event_overflow";
    }
    for (unsigned i = 0; i < EVENT_CAPACITY; ++i) {
        wifi_port_event_t event;
        portENTER_CRITICAL(&s_lock);
        const bool have_event = s_count != 0;
        if (have_event) { event = s_events[s_head]; s_head = (s_head + 1) % EVENT_CAPACITY; --s_count; }
        portEXIT_CRITICAL(&s_lock);
        if (!have_event) break;
        if (s_phase == STOPPING) {
            if (event.kind == WIFI_PORT_STOPPED) {
                s_radio_started = false;
                if (s_stop_reason != NULL) failure(s_stop_reason, s_stop_error, 0, now);
                else s_phase = OFF;
            }
            continue;
        }
        if (event.kind == WIFI_PORT_STOPPED && s_radio_started) {
            s_radio_started = false;
            failure("station_stopped", ESP_FAIL, 0, now);
            continue;
        }
        if (event.kind == WIFI_PORT_STARTED && s_phase == STARTING) connect_station(now);
        else if (event.kind == WIFI_PORT_ASSOCIATED && s_phase == ASSOCIATING) {
            s_phase = ADDRESSING;
            s_work.stage = "obtaining_address";
            s_deadline = now + INT64_C(20000000);
        } else if (event.kind == WIFI_PORT_ADDRESS && (s_phase == ADDRESSING || s_phase == UP)) {
            if (event.address[0] == 0) continue;
            s_phase = UP;
            s_work.state = MONITOR_WIFI_CONNECTED;
            s_work.stage = "connected";
            memcpy(s_work.address, event.address, sizeof(s_work.address));
            s_work.address[15] = 0;
            s_work.error = ESP_OK;
            s_work.disconnect_reason = 0;
            s_backoff_ms = 1000;
        } else if (event.kind == WIFI_PORT_ADDRESS_LOST && s_phase == UP) {
            s_phase = ADDRESSING;
            s_work.state = MONITOR_WIFI_CONNECTING;
            s_work.stage = "obtaining_address";
            s_work.address[0] = 0;
            s_deadline = now + INT64_C(20000000);
        } else if (event.kind == WIFI_PORT_DISCONNECTED &&
                   (s_phase == ASSOCIATING || s_phase == ADDRESSING || s_phase == UP)) {
            const char *stage = event.reason == 201 ? "ap_unavailable" :
                                (event.reason == 202 || event.reason == 15 || event.reason == 204) ?
                                "authentication_failed" : "network_lost";
            failure(stage, ESP_FAIL, event.reason, now);
        }
    }
    if (s_phase == STOPPING && now >= s_deadline) {
        s_phase = FAILED; s_work.state = MONITOR_WIFI_FAILURE;
        s_work.stage = "stop_timeout"; s_work.error = ESP_ERR_TIMEOUT;
    } else if ((s_phase == STARTING || s_phase == ASSOCIATING || s_phase == ADDRESSING) && now >= s_deadline) {
        const char *stage = s_phase == STARTING ? "start_timeout" :
                            s_phase == ADDRESSING ? "address_timeout" : "association_timeout";
        if (s_phase == STARTING) stop_station(now, stage, ESP_ERR_TIMEOUT);
        else { (void)wifi_port_disconnect(); failure(stage, ESP_ERR_TIMEOUT, 0, now); }
    }
    if (s_phase == OFF) {
        s_work.address[0] = 0;
        s_work.error = ESP_OK;
        s_work.retry_in_ms = 0;
        if (!settings.valid) {
            s_work.state = MONITOR_WIFI_FAILURE; s_work.stage = "settings_invalid";
            s_work.error = ESP_ERR_INVALID_STATE;
        } else if (!settings.configured) {
            s_work.state = MONITOR_WIFI_SETUP; s_work.stage = "setup_needed";
            s_work.applied_revision = settings.revision;
        } else {
            if (s_selected_revision != settings.revision) s_backoff_ms = 1000;
            s_selected_revision = settings.revision;
            esp_err_t error = wifi_port_configure(&settings);
            if (error == ESP_OK) error = wifi_port_start();
            if (error == ESP_OK) {
                s_radio_started = true; s_phase = STARTING;
                s_work.applied_revision = settings.revision;
                s_work.state = MONITOR_WIFI_CONNECTING; s_work.stage = "starting";
                s_deadline = now + INT64_C(5000000);
            } else failure("apply_failed", error, 0, now);
        }
    } else if (s_phase == BACKOFF && now >= s_deadline) {
        if (s_radio_started) connect_station(now);
        else s_phase = OFF;
    }
    s_work.retry_in_ms = s_phase == BACKOFF && s_deadline > now ? (uint32_t)((s_deadline - now + 999) / 1000) : 0;
    publish();
    volatile unsigned char *secret = (volatile unsigned char *)&settings;
    for (size_t i = 0; i < sizeof(settings); ++i) secret[i] = 0;
}

size_t monitor_wifi_status_json(char *output, size_t capacity)
{
    monitor_wifi_status_t status;
    monitor_wifi_get_status(&status);
    const char *state = status.state == MONITOR_WIFI_SETUP ? "setup_needed" :
                        status.state == MONITOR_WIFI_CONNECTING ? "connecting" :
                        status.state == MONITOR_WIFI_CONNECTED ? "connected" : "failure";
    const int count = snprintf(output, capacity,
        "{\"state\":\"%s\",\"stage\":\"%s\",\"address\":\"%s\",\"saved_revision\":%" PRIu32
        ",\"applied_revision\":%" PRIu32 ",\"attempts\":%" PRIu32 ",\"retry_in_ms\":%" PRIu32
        ",\"error\":%d,\"disconnect_reason\":%u,\"inspection\":\"see_https_status\",\"mqtt\":\"not_implemented\"}",
        state, status.stage, status.address, status.saved_revision, status.applied_revision,
        status.attempts, status.retry_in_ms, status.error, status.disconnect_reason);
    return count > 0 && (size_t)count < capacity ? (size_t)count : 0;
}
