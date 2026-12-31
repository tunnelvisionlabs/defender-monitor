idf_component_register(
    SRCS "app_main.c"
    PRIV_REQUIRES monitor_camera monitor_preview monitor_build monitor_inspect monitor_settings monitor_wifi monitor_calibration monitor_recognition monitor_ota json esp_app_format esp_system spi_flash esp_psram
                  esp_timer heap freertos
)
