#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "wifi_port.h"
typedef struct {
    int64_t now_us;
    monitor_wifi_settings_t settings, applied;
    bool running, auto_start, auto_stop;
    unsigned starts, stops, connects, disconnects;
    esp_err_t init_error, configure_error, start_error, stop_error, connect_error;
} fake_wifi_t;
extern fake_wifi_t fake_wifi;
void fake_wifi_reset(void);
void fake_wifi_event(wifi_port_event_kind_t kind, unsigned reason, const char *address);
