#include "fake_wifi.h"
#include "freertos/FreeRTOS.h"
#include <assert.h>
#include <string.h>

fake_wifi_t fake_wifi;
static wifi_port_callback_t s_callback;
void fake_wifi_reset(void)
{
    memset(&fake_wifi, 0, sizeof(fake_wifi));
    fake_wifi.now_us = 1000000;
    fake_wifi.auto_start = fake_wifi.auto_stop = true;
    fake_wifi.settings.valid = true;
}
void fake_wifi_event(wifi_port_event_kind_t kind, unsigned reason, const char *address)
{
    wifi_port_event_t event = {.kind = kind, .reason = reason};
    if (address != NULL) { assert(strlen(address) < sizeof(event.address)); strcpy(event.address, address); }
    assert(s_callback != NULL);
    s_callback(&event);
}
void monitor_settings_get_wifi(monitor_wifi_settings_t *output) { *output = fake_wifi.settings; }
int64_t esp_timer_get_time(void) { return fake_wifi.now_us; }
void fake_enter_critical(portMUX_TYPE *lock) { (void)lock; }
void fake_exit_critical(portMUX_TYPE *lock) { (void)lock; }
esp_err_t wifi_port_init(wifi_port_callback_t callback) { s_callback = callback; return fake_wifi.init_error; }
esp_err_t wifi_port_configure(const monitor_wifi_settings_t *settings)
{
    assert(!fake_wifi.running);
    if (fake_wifi.configure_error == ESP_OK) fake_wifi.applied = *settings;
    return fake_wifi.configure_error;
}
esp_err_t wifi_port_start(void)
{
    assert(!fake_wifi.running);
    ++fake_wifi.starts;
    if (fake_wifi.start_error != ESP_OK) return fake_wifi.start_error;
    fake_wifi.running = true;
    if (fake_wifi.auto_start) fake_wifi_event(WIFI_PORT_STARTED, 0, NULL);
    return ESP_OK;
}
esp_err_t wifi_port_stop(void)
{
    assert(fake_wifi.running);
    ++fake_wifi.stops;
    if (fake_wifi.stop_error != ESP_OK) return fake_wifi.stop_error;
    fake_wifi.running = false;
    if (fake_wifi.auto_stop) fake_wifi_event(WIFI_PORT_STOPPED, 0, NULL);
    return ESP_OK;
}
esp_err_t wifi_port_connect(void)
{
    assert(fake_wifi.running);
    ++fake_wifi.connects;
    return fake_wifi.connect_error;
}
esp_err_t wifi_port_disconnect(void)
{
    assert(fake_wifi.running);
    ++fake_wifi.disconnects;
    fake_wifi_event(WIFI_PORT_DISCONNECTED, 8, NULL);
    return ESP_OK;
}
