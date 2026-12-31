cmake_minimum_required(VERSION 3.20)
project(water_monitor_tests LANGUAGES CXX)
enable_testing()

# Use the same serializer that the ESPHome build resolved for the device.
set(ARDUINOJSON_INCLUDE_DIR "" CACHE PATH "ArduinoJson src directory from the ESPHome build")
if(NOT EXISTS "${ARDUINOJSON_INCLUDE_DIR}/ArduinoJson.h")
    message(FATAL_ERROR "Set ARDUINOJSON_INCLUDE_DIR as described in esphome/README.md")
endif()

foreach(suite IN ITEMS demand_phase distance_rate forecast_burst forecast_demand forecast_gap
                       forecast_latency forecast_node forecast_settings ld8001h_reader
                       loss_history loss_monitor loss_retention loss_storage loss_window myron_tds
                       pressure_startup pressure_recognition pressure_settings
                       pressure_shutdown pressure_flush pressure_diagnostics pressure_trace_response
                       radar_availability radar_averaging radar_fallback radar_reporting radar_trace
                       rate_comparison rate_forecast rate_phase rate_radar
                       refill_cycle refill_gap refill_history refill_levels refill_missed
                       refill_reporting refill_settings refill_shutdown refill_timing refill_watch
                       reporting_gate reserve_forecast tank_radar tank_rate tank_volume water_demand)
    add_executable(${suite}_tests ${suite}_tests.cpp)
    target_compile_features(${suite}_tests PRIVATE cxx_std_17)
    target_include_directories(${suite}_tests PRIVATE ../../esphome/water-system-monitor)
    add_test(NAME water_monitor.${suite} COMMAND ${suite}_tests)
endforeach()
target_include_directories(demand_phase_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(forecast_burst_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(forecast_gap_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(forecast_node_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(loss_monitor_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(loss_retention_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(pressure_trace_response_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(pressure_diagnostics_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(radar_trace_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(rate_phase_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(refill_cycle_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(refill_gap_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(refill_history_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(refill_missed_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(refill_reporting_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(refill_settings_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(refill_shutdown_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(refill_timing_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(refill_watch_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
target_include_directories(reserve_forecast_tests SYSTEM PRIVATE "${ARDUINOJSON_INCLUDE_DIR}")
