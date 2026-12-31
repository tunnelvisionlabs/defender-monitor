#include "wifi_port.h"
#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

static wifi_port_callback_t s_callback;
static esp_netif_t *s_netif;

static void event_handler(void *argument, esp_event_base_t base, int32_t id, void *data)
{
    (void)argument;
    wifi_port_event_t event = {0};
    if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_STA_START: event.kind = WIFI_PORT_STARTED; break;
        case WIFI_EVENT_STA_STOP: event.kind = WIFI_PORT_STOPPED; break;
        case WIFI_EVENT_STA_CONNECTED: event.kind = WIFI_PORT_ASSOCIATED; break;
        case WIFI_EVENT_STA_DISCONNECTED:
            event.kind = WIFI_PORT_DISCONNECTED;
            event.reason = ((const wifi_event_sta_disconnected_t *)data)->reason;
            break;
        default: return;
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ip = data;
        if (ip->esp_netif != s_netif || ip->ip_info.ip.addr == 0) return;
        event.kind = WIFI_PORT_ADDRESS;
        esp_ip4addr_ntoa(&ip->ip_info.ip, event.address, sizeof(event.address));
    } else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
        event.kind = WIFI_PORT_ADDRESS_LOST;
    } else return;
    s_callback(&event);
}

esp_err_t wifi_port_init(wifi_port_callback_t callback)
{
    /* Suppress SDK informational records containing SSID/BSSID/address data.
     * Our public lifecycle reports redacted stages instead. No verbosity downgrade
     * is needed for certificate verification or any transport security setting. */
    esp_log_level_set("wifi", ESP_LOG_NONE);
    esp_log_level_set("wifi_init", ESP_LOG_NONE);
    esp_log_level_set("wpa", ESP_LOG_NONE);
    esp_log_level_set("esp_netif_handlers", ESP_LOG_NONE);
    esp_err_t error = nvs_flash_init(); /* PHY/system NVS; never erase on failure. */
    if (error != ESP_OK) return error;
    error = esp_netif_init();
    if (error != ESP_OK) return error;
    error = esp_event_loop_create_default();
    if (error != ESP_OK && error != ESP_ERR_INVALID_STATE) return error;
    s_netif = esp_netif_create_default_wifi_sta();
    if (s_netif == NULL) return ESP_ERR_NO_MEM;
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    init.nvs_enable = 0; /* monitor_cfg is the only credential store. */
    error = esp_wifi_init(&init);
    if (error != ESP_OK) { esp_netif_destroy_default_wifi(s_netif); s_netif = NULL; return error; }
    s_callback = callback;
    error = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, event_handler, NULL);
    if (error == ESP_OK) error = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, event_handler, NULL);
    if (error == ESP_OK) error = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_LOST_IP, event_handler, NULL);
    if (error == ESP_OK) error = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (error == ESP_OK) error = esp_wifi_set_mode(WIFI_MODE_STA);
    if (error == ESP_OK) error = esp_netif_set_hostname(s_netif, "defender-monitor");
    if (error != ESP_OK) {
        esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, event_handler);
        esp_event_handler_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, event_handler);
        esp_event_handler_unregister(IP_EVENT, IP_EVENT_STA_LOST_IP, event_handler);
        esp_wifi_deinit();
        esp_netif_destroy_default_wifi(s_netif);
        s_netif = NULL;
    }
    return error;
}

esp_err_t wifi_port_configure(const monitor_wifi_settings_t *settings)
{
    wifi_config_t config = {0};
    memcpy(config.sta.ssid, settings->ssid, strlen(settings->ssid));
    memcpy(config.sta.password, settings->password, strlen(settings->password));
    config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    config.sta.pmf_cfg.capable = true;
    config.sta.pmf_cfg.required = false;
    config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    config.sta.failure_retry_cnt = 0; /* The controller owns bounded retries. */
    const esp_err_t error = esp_wifi_set_config(WIFI_IF_STA, &config);
    volatile unsigned char *bytes = (volatile unsigned char *)&config;
    for (size_t i = 0; i < sizeof(config); ++i) bytes[i] = 0;
    return error;
}
esp_err_t wifi_port_start(void) { return esp_wifi_start(); }
esp_err_t wifi_port_stop(void) { return esp_wifi_stop(); }
esp_err_t wifi_port_connect(void) { return esp_wifi_connect(); }
esp_err_t wifi_port_disconnect(void) { return esp_wifi_disconnect(); }
