idf_component_register(SRCS "monitor_wifi.c" "wifi_sdk.c"
    INCLUDE_DIRS "include" PRIV_INCLUDE_DIRS "."
    PRIV_REQUIRES monitor_settings esp_wifi esp_netif esp_event nvs_flash esp_timer freertos log)
