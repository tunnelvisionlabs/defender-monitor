idf_component_register(SRCS "monitor_build.c" INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_app_format)

set(release_file "${PROJECT_DIR}/release.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${release_file}")
file(READ "${release_file}" release)
foreach(key version hardware_profile layout_id storage_abi)
    string(JSON value GET "${release}" "${key}")
    if(NOT value MATCHES "^[A-Za-z0-9_.-]+$")
        message(FATAL_ERROR "Unsafe or missing release field: ${key}")
    endif()
    set("MONITOR_${key}" "${value}")
endforeach()
if(NOT CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE OR NOT CONFIG_PARTITION_TABLE_CUSTOM
   OR NOT CONFIG_PARTITION_TABLE_CUSTOM_FILENAME STREQUAL "partitions.csv")
    message(FATAL_ERROR "Refresh sdkconfig: monitor requires its OTA layout and rollback-capable bootloader.")
endif()
configure_file(monitor_build_config.h.in "${CMAKE_CURRENT_BINARY_DIR}/monitor_build_config.h" @ONLY)
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
