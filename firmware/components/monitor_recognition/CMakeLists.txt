idf_component_register(SRCS "monitor_recognition.c"
    INCLUDE_DIRS "include"
    REQUIRES monitor_calibration monitor_camera
    PRIV_REQUIRES esp_timer heap freertos)
