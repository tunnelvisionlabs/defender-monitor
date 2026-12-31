idf_component_register(SRCS "monitor_ota.c" "ota_native.c" "ota_selection.c" "ota_boot.c" "ota_boot_native.c"
    INCLUDE_DIRS "include" PRIV_INCLUDE_DIRS "."
    PRIV_REQUIRES monitor_build monitor_camera monitor_settings monitor_wifi monitor_preview monitor_calibration
                  app_update esp_app_format esp_http_client esp_partition spi_flash
                  esp_timer heap freertos json mbedtls bootloader_support esp_hw_support hal esp_system)

# Explicit bench-only build variants. They never affect a confirmed baseline
# boot; distinct linked code produces distinct ELF hashes for exact verification.
set(MONITOR_OTA_TEST_FAULT "none" CACHE STRING "OTA bench fixture: none, health, hang, reset, healthy")
set(ota_fixture_modes none health hang reset healthy)
list(FIND ota_fixture_modes "${MONITOR_OTA_TEST_FAULT}" ota_fixture_index)
if(ota_fixture_index LESS 0)
    message(FATAL_ERROR "Unknown MONITOR_OTA_TEST_FAULT fixture")
endif()
target_compile_definitions(${COMPONENT_LIB} PRIVATE MONITOR_OTA_TEST_FAULT=${ota_fixture_index})
