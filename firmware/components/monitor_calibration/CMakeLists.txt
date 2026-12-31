idf_component_register(SRCS "calibration_profile.c" "monitor_calibration.c"
    INCLUDE_DIRS "include" PRIV_INCLUDE_DIRS "."
    REQUIRES monitor_camera
    PRIV_REQUIRES monitor_preview monitor_settings json nvs_flash esp_timer heap freertos)
