#pragma once
#include "monitor_settings.h"

/* Native station boundary. Events carry owned copies; the callback never waits
 * or calls network APIs. STOPPED is the reconfiguration barrier. This is private
 * to this component, not a second network abstraction for application consumers.
 */
typedef enum { WIFI_PORT_STARTED, WIFI_PORT_STOPPED, WIFI_PORT_ASSOCIATED,
               WIFI_PORT_DISCONNECTED, WIFI_PORT_ADDRESS, WIFI_PORT_ADDRESS_LOST } wifi_port_event_kind_t;
typedef struct { wifi_port_event_kind_t kind; unsigned reason; char address[16]; } wifi_port_event_t;
typedef void (*wifi_port_callback_t)(const wifi_port_event_t *event);
esp_err_t wifi_port_init(wifi_port_callback_t callback);
esp_err_t wifi_port_configure(const monitor_wifi_settings_t *settings);
esp_err_t wifi_port_start(void);
esp_err_t wifi_port_stop(void);
esp_err_t wifi_port_connect(void);
esp_err_t wifi_port_disconnect(void);
