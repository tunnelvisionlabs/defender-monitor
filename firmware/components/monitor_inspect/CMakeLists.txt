idf_component_register(SRCS "inspect_protocol.c" "settings_transfer.c" "monitor_inspect.c"
                           "inspect_service.c" "inspect_device.c" "inspect_http.c" "inspect_https.c"
    INCLUDE_DIRS "include" PRIV_INCLUDE_DIRS "."
    PRIV_REQUIRES monitor_camera monitor_preview monitor_build monitor_settings monitor_wifi monitor_calibration monitor_recognition monitor_ota esp_driver_usb_serial_jtag
                  esp_app_format esp_system spi_flash esp_psram esp_timer heap log freertos app_update esp_https_server nvs_flash)
