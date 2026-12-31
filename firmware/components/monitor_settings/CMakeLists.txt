idf_component_register(SRCS "monitor_settings.c" "settings_crypto.c"
    INCLUDE_DIRS "include" PRIV_INCLUDE_DIRS "."
    PRIV_REQUIRES nvs_flash json mbedtls esp_hw_support freertos)
