idf_component_register(SRCS "monitor_ota.c" "ota_native.c"
    INCLUDE_DIRS "include" PRIV_INCLUDE_DIRS "."
    PRIV_REQUIRES monitor_build monitor_camera monitor_settings monitor_wifi
                  app_update esp_app_format esp_http_client esp_partition spi_flash
                  esp_timer heap freertos json mbedtls bootloader_support)
