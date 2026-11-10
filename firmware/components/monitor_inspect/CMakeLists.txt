idf_component_register(SRCS "inspect_protocol.c" "settings_transfer.c" "monitor_inspect.c"
    INCLUDE_DIRS "include" PRIV_INCLUDE_DIRS "."
    PRIV_REQUIRES monitor_camera monitor_preview monitor_build monitor_settings monitor_wifi esp_driver_usb_serial_jtag
                  esp_app_format esp_system spi_flash esp_psram esp_timer heap log freertos app_update)
