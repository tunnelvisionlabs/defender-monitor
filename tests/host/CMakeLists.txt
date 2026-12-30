cmake_minimum_required(VERSION 3.22)
project(defender_host_tests LANGUAGES C)
enable_testing()

set(camera_component "${CMAKE_CURRENT_LIST_DIR}/../../firmware/components/monitor_camera")
set(camera_driver "${CMAKE_CURRENT_LIST_DIR}/../../firmware/managed_components/espressif__esp32-camera")
if(NOT EXISTS "${camera_driver}/driver/include/esp_camera.h")
    message(FATAL_ERROR "Configure/build firmware first to resolve its locked camera dependency.")
endif()

# Compile the real capture component against the pinned driver's public headers.
# Only SDK functions/types below the component boundary are replaced by fakes.
add_executable(camera_tests
    "${camera_component}/monitor_camera.c"
    camera_tests.c
    fakes/fake_sdk.c
)
target_include_directories(camera_tests PRIVATE
    "${camera_component}/include"
    fakes
    "${camera_driver}/driver/include"
    "${camera_driver}/conversions/include"
    "${CMAKE_CURRENT_LIST_DIR}/../../firmware/managed_components/espressif__esp_jpeg/include"
)
set_target_properties(camera_tests PROPERTIES
    C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO
)
if(MSVC)
    target_compile_options(camera_tests PRIVATE /W4 /WX)
else()
    target_compile_options(camera_tests PRIVATE -Wall -Wextra -Werror)
endif()

set(camera_scenarios
    controls_validate_before_writes_and_reject_live_leases
    manual_controls_exclude_old_and_settling_sources
    partial_control_failure_restores_prior_modes
    manual_register_mismatch_does_not_confirm_application
    failed_control_restore_blocks_capture_until_repaired
    settings_require_initialized_camera
    settings_report_cached_controls_without_acquiring
    uninitialized_has_no_frame
    recorded_profile_uses_one_psram_buffer
    missing_psram_is_not_ready
    sdk_initialization_failure_is_not_ready
    gpio_failure_stops_initialization
    wrong_sensor_is_rejected
    missing_sensor_is_rejected
    cleanup_failure_keeps_original_error
    reinitialization_preserves_session_and_progress
    identical_scene_with_new_timestamp_is_new_acquisition
    timeout_preserves_historical_progress
    held_frame_prevents_new_acquisition
    acquiring_into_live_lease_preserves_it
    copied_lease_cannot_release_buffer
    double_release_does_not_return_buffer_again
    source_timestamp_is_not_receive_time
    stale_frame_is_returned_without_delivery
    duplicate_timestamp_is_not_new_acquisition
    backwards_timestamp_is_not_new_acquisition
    future_timestamp_is_rejected
    invalid_timeval_is_rejected
    malformed_frame_is_returned_without_delivery
    unexpected_pixel_format_is_rejected
    missing_image_bytes_are_rejected
    zero_capture_timestamp_is_rejected
    bad_frame_does_not_prevent_fresh_recovery
    maximum_allowed_age_is_inclusive
    invalid_arguments_do_not_acquire
)
foreach(scenario IN LISTS camera_scenarios)
    add_test(NAME "camera.${scenario}" COMMAND camera_tests "${scenario}")
endforeach()

set(preview_component "${CMAKE_CURRENT_LIST_DIR}/../../firmware/components/monitor_preview")
add_executable(preview_tests
    "${preview_component}/monitor_preview.c"
    "${preview_component}/preview_text.c"
    preview_tests.c
    fakes/fake_preview.c
)
target_include_directories(preview_tests PRIVATE
    "${preview_component}/include" "${preview_component}"
    "${camera_component}/include" fakes
)
set_target_properties(preview_tests PROPERTIES
    C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO
)
if(MSVC)
    target_compile_options(preview_tests PRIVATE /W4 /WX)
else()
    target_compile_options(preview_tests PRIVATE -Wall -Wextra -Werror)
endif()
set(preview_scenarios
    segment_outlines_follow_slanted_edges_and_native_reflection
    invalid_segment_shapes_preserve_current_view
    alignment_crop_preserves_orientation_and_expected_outline
    alignment_integer_zoom_keeps_equal_unblended_pixel_blocks
    alignment_odd_zoom_keeps_equal_unblended_pixel_blocks
    oversized_alignment_reduces_without_blending_or_clipping
    alignment_changes_wait_for_new_pixels_and_preserve_dma
    invalid_alignment_region_preserves_existing_view
    uninitialized_does_not_draw_or_borrow
    allocation_failure_releases_fixed_pool
    canvas_allocation_failure_releases_fixed_pool
    complete_source_corners_and_rgb_bytes_survive_scaling
    camera_bytes_can_be_reused_immediately_after_submit
    slow_display_keeps_only_latest_without_holding_capture
    source_expiry_blanks_image_without_new_capture
    queued_image_expires_before_display_is_available
    native_initialization_delay_does_not_make_old_image_current
    capture_failure_invalidates_pending_image_and_recovers
    failure_during_dma_preserves_canvas_then_blanks
    draw_error_does_not_count_as_render_and_next_source_recovers
    display_initialization_retries_at_bounded_interval
    initialization_retry_delay_starts_after_failed_call
    duplicate_or_backwards_identity_does_not_refresh
    new_session_preserves_new_source_identity
    same_scene_new_source_is_rendered_with_new_identity
    invalid_or_expired_source_is_not_published
    maximum_source_age_is_inclusive
    status_reads_and_ticks_do_not_renew_source
    network_feedback_keeps_complete_image_and_source_freshness
    ota_progress_symbols_render_without_cropping_image
    invalid_api_calls_preserve_initialized_preview
)
foreach(scenario IN LISTS preview_scenarios)
    add_test(NAME "preview.${scenario}" COMMAND preview_tests "${scenario}")
endforeach()

set(inspect_component "${CMAKE_CURRENT_LIST_DIR}/../../firmware/components/monitor_inspect")
add_executable(inspect_protocol_tests
    "${inspect_component}/inspect_protocol.c" inspect_protocol_tests.c)
target_include_directories(inspect_protocol_tests PRIVATE "${inspect_component}")
set_target_properties(inspect_protocol_tests PROPERTIES
    C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(inspect_protocol_tests PRIVATE /W4 /WX)
else()
    target_compile_options(inspect_protocol_tests PRIVATE -Wall -Wextra -Werror)
endif()
add_test(NAME inspection.protocol_boundary_scenarios COMMAND inspect_protocol_tests)

# Reuse the pinned SDK's real JSON and TLS libraries. Only flash/entropy are
# simulated; malformed certificates and mismatched keys use production crypto.
set(MONITOR_IDF_PATH "$ENV{IDF_PATH}" CACHE PATH "Pinned ESP-IDF source directory")
if(NOT EXISTS "${MONITOR_IDF_PATH}/components/json/cJSON/cJSON.c")
    message(FATAL_ERROR "Set IDF_PATH or MONITOR_IDF_PATH to the pinned SDK for settings tests.")
endif()
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
add_subdirectory("${MONITOR_IDF_PATH}/components/mbedtls/mbedtls" mbedtls EXCLUDE_FROM_ALL)
set(settings_component "${CMAKE_CURRENT_LIST_DIR}/../../firmware/components/monitor_settings")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/settings_fixture.h"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/make_settings_fixture.py"
            "${CMAKE_CURRENT_BINARY_DIR}/settings_fixture.h"
    DEPENDS make_settings_fixture.py "${CMAKE_CURRENT_LIST_DIR}/../../tools/setup_monitor.py")
add_executable(settings_tests
    "${settings_component}/monitor_settings.c" "${settings_component}/settings_crypto.c"
    "${MONITOR_IDF_PATH}/components/json/cJSON/cJSON.c"
    "${inspect_component}/settings_transfer.c" "${inspect_component}/inspect_protocol.c"
    settings_tests.c fakes/fake_settings.c "${CMAKE_CURRENT_BINARY_DIR}/settings_fixture.h")
target_include_directories(settings_tests PRIVATE "${settings_component}/include"
    "${settings_component}" "${inspect_component}" fakes "${MONITOR_IDF_PATH}/components/json/cJSON"
    "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(settings_tests PRIVATE mbedx509 mbedcrypto)
set_target_properties(settings_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(settings_tests PRIVATE /W4 /WX)
else()
    target_compile_options(settings_tests PRIVATE -Wall -Wextra -Werror)
endif()
set(settings_scenarios
    absent_settings_require_explicit_identity
    wifi_only_save_has_no_broker_or_secret_readback
    replacement_preserves_identity_pairing_and_other_settings
    invalid_replacements_never_write
    unsupported_or_corrupt_records_are_not_replaced
    unsupported_settings_cannot_be_replaced
    initialization_failure_never_erases_or_regenerates
    failed_identity_save_cannot_regenerate_this_boot
    interrupted_save_preserves_confirmed_record_and_blocks_retry
    failed_blob_write_preserves_confirmed_record
    saved_records_reload_without_identity_change
    re_pair_changes_access_without_changing_identity
    invalid_certificate_key_or_identity_never_replaces_pairing
    upload_requires_complete_ordered_checked_unexpired_record)
foreach(scenario IN LISTS settings_scenarios)
    add_test(NAME "settings.${scenario}" COMMAND settings_tests "${scenario}")
endforeach()

set(wifi_component "${CMAKE_CURRENT_LIST_DIR}/../../firmware/components/monitor_wifi")
add_executable(wifi_tests "${wifi_component}/monitor_wifi.c" wifi_tests.c fakes/fake_wifi.c)
target_include_directories(wifi_tests PRIVATE "${wifi_component}/include" "${wifi_component}"
    "${settings_component}/include" fakes)
set_target_properties(wifi_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(wifi_tests PRIVATE /W4 /WX)
else()
    target_compile_options(wifi_tests PRIVATE -Wall -Wextra -Werror)
endif()
set(wifi_scenarios
    missing_settings_need_setup_without_radio_connection
    invalid_storage_stays_visible_without_connecting
    driver_failure_does_not_claim_setup_or_connection
    wifi_only_startup_requires_association_and_address
    wrong_credentials_retry_with_capped_backoff
    unavailable_ap_has_actionable_redacted_feedback
    address_timeout_disconnects_before_retry
    association_timeout_recovers_after_retry
    network_loss_clears_address_and_recovers
    unexpected_station_stop_cannot_remain_connected
    offline_reconnect_preserves_settings_and_clears_address
    address_loss_requires_new_address
    changed_settings_wait_for_stop_and_apply_latest_snapshot
    unconfigure_stops_radio_without_identity_or_pairing_mutation
    stop_timeout_is_failure_instead_of_applying_over_live_radio
    event_overflow_invalidates_connected_status
    start_timeout_restarts_with_bounded_failure_feedback
    apply_failure_does_not_confirm_revision_and_retries)
foreach(scenario IN LISTS wifi_scenarios)
    add_test(NAME "wifi.${scenario}" COMMAND wifi_tests "${scenario}")
endforeach()

set(recognition_component "${CMAKE_CURRENT_LIST_DIR}/../../firmware/components/monitor_recognition")
add_executable(inspection_service_tests "${inspect_component}/inspect_service.c"
    "${recognition_component}/monitor_recognition.c"
    "${inspect_component}/inspect_http.c" "${inspect_component}/inspect_protocol.c"
    inspection_service_tests.c fakes/fake_inspection.c)
target_include_directories(inspection_service_tests PRIVATE "${inspect_component}"
    "${recognition_component}/include"
    "${camera_component}/include" "${settings_component}/include"
    "${CMAKE_CURRENT_LIST_DIR}/../../firmware/components/monitor_calibration/include"
    "${CMAKE_CURRENT_LIST_DIR}/../../firmware/components/monitor_ota/include" fakes)
set_target_properties(inspection_service_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(inspection_service_tests PRIVATE /W4 /WX)
else()
    target_compile_options(inspection_service_tests PRIVATE -Wall -Wextra -Werror)
endif()
set(inspection_scenarios
    observation_http_returns_unknown_without_source
    unauthorized_observation_cannot_read_a_result
    observation_payload_is_rejected
    upload_http_delivers_exact_body_then_reports_status
    upload_http_authentication_precedes_body_and_claim
    upload_http_wrong_session_precedes_body
    upload_http_size_bound_precedes_body
    upload_http_backpressure_preserves_pending_bytes
    upload_http_truncated_body_aborts_stream
    pending_boot_keeps_read_only_inspection_available
    pending_boot_rejects_calibration_mutation
    authorized_activate_ota_payload_reaches_owner
    authorized_ota_payload_reaches_staging_owner
    unauthorized_ota_payload_is_not_read_or_queued
    truncated_ota_payload_cannot_reach_owner
    authorized_calibration_payload_reaches_shared_owner_path
    unauthorized_calibration_payload_is_not_read_or_applied
    truncated_calibration_payload_cannot_reach_owner
    snapshot_copy_survives_camera_buffer_reuse
    conflicting_transports_cannot_acquire_another_snapshot
    interrupted_writer_releases_snapshot_for_new_request
    slow_writer_deadline_releases_snapshot
    capture_timeout_releases_pending_request
    stale_copy_is_never_presented_as_a_current_snapshot
    malformed_source_cannot_complete_pending_snapshot
    authorized_http_snapshot_uses_shared_response_contract
    unauthorized_request_never_reads_body_or_acquires_image
    overlong_bearer_is_not_a_valid_token_prefix
    re_pair_invalidates_old_credentials_before_listener_restart
    oversized_body_is_rejected_without_reading
    remote_setup_operation_is_rejected_without_mutation
    truncated_http_body_cannot_start_a_snapshot
    lost_connection_before_request_cannot_acquire_a_snapshot)
foreach(scenario IN LISTS inspection_scenarios)
    add_test(NAME "inspection_service.${scenario}" COMMAND inspection_service_tests "${scenario}")
endforeach()

set(calibration_component "${CMAKE_CURRENT_LIST_DIR}/../../firmware/components/monitor_calibration")
add_executable(calibration_tests
    "${calibration_component}/calibration_profile.c" "${calibration_component}/monitor_calibration.c"
    "${camera_component}/monitor_camera.c" "${MONITOR_IDF_PATH}/components/json/cJSON/cJSON.c"
    calibration_tests.c fakes/fake_calibration.c fakes/fake_sdk.c)
target_include_directories(calibration_tests PRIVATE "${calibration_component}/include" "${calibration_component}"
    "${settings_component}/include"
    "${camera_component}/include" "${preview_component}/include" fakes
    "${camera_driver}/driver/include" "${camera_driver}/conversions/include"
    "${CMAKE_CURRENT_LIST_DIR}/../../firmware/managed_components/espressif__esp_jpeg/include"
    "${MONITOR_IDF_PATH}/components/json/cJSON")
set_target_properties(calibration_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(calibration_tests PRIVATE /W4 /WX)
else()
    target_compile_options(calibration_tests PRIVATE -Wall -Wextra -Werror)
endif()
set(calibration_scenarios
    recognition_receives_only_active_matching_frame_profiles
    segment_geometry_round_trips_saves_and_selects_outlines
    segment_profile_reloads_after_boot
    invalid_segment_geometry_preserves_the_active_profile
    unknown_segment_geometry_remains_unknown
    pending_work_cannot_look_like_final_applied_or_durable_state
    pairing_revocation_prevents_a_queued_network_mutation
    undersized_reply_buffer_cannot_start_a_mutation
    profile_for_other_device_is_rejected_before_camera_io
    incompatible_saved_image_context_is_not_applied
    foreign_stale_or_wrong_generation_frames_cannot_confirm_profile
    manual_tuning_invalidates_alignment_and_preserves_saved_profile
    unconfigured_status_exposes_limits_without_storage_writes
    profile_application_and_alignment_use_confirmed_frames
    invalid_replacement_preserves_the_active_profile
    wrong_boot_or_revision_cannot_change_controls
    failed_camera_apply_preserves_profile_and_reconfirms_restore
    save_commits_and_reads_back_one_complete_record
    failed_save_preserves_confirmed_state_and_blocks_retry
    saved_profile_waits_for_current_frame_after_boot
    corrupt_saved_data_cannot_be_silently_replaced
    storage_initialization_error_does_not_block_volatile_calibration
    expired_queued_request_has_no_camera_or_storage_side_effects
    another_caller_cannot_steal_a_completed_reply
    invalid_json_shapes_and_regions_preserve_output)
foreach(scenario IN LISTS calibration_scenarios)
    add_test(NAME "calibration.${scenario}" COMMAND calibration_tests "${scenario}")
endforeach()

add_executable(recognition_tests "${recognition_component}/monitor_recognition.c"
    recognition_tests.c fakes/fake_recognition.c)
target_include_directories(recognition_tests PRIVATE "${recognition_component}/include"
    "${calibration_component}/include" "${camera_component}/include" fakes)
set_target_properties(recognition_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(recognition_tests PRIVATE /W4 /WX)
else()
    target_compile_options(recognition_tests PRIVATE -Wall -Wextra -Werror)
endif()
foreach(scenario
    pf_entry_is_immediate_without_tds_or_leds
    pf_accepts_both_controlled_padding_presentations
    pf_entry_bypasses_off_recovery_delay
    bar_tip_halos_do_not_replace_center_evidence
    flashing_status_led_does_not_delay_generic_pf
    dark_phase_is_unknown_with_historical_fault
    partial_characters_never_accumulate_into_pf
    recovery_requires_three_fresh_off_frames_over_500ms
    uncertainty_restarts_recovery_confirmation
    unchanged_off_renews_only_from_new_acquisitions
    cached_or_backwards_frames_cannot_renew_or_recover
    reads_expire_a_stopped_producer_without_renewal
    stale_capture_cannot_confirm_a_fault
    expiry_during_processing_cannot_create_history
    capture_failure_does_not_clear_or_refresh_fault_history
    missing_calibration_never_uses_cached_geometry
    unknown_geometry_cannot_establish_pf_or_off
    extra_strokes_in_unknown_regions_veto_false_off
    ambiguous_bar_intensity_is_not_off_or_recovery
    unsupported_codes_and_white_glare_remain_unknown
    invalid_geometry_never_creates_a_reading
    geometry_and_control_changes_restart_recovery
    boot_change_cannot_reuse_old_fault_or_confirmation
    long_capture_gap_restarts_off_confirmation
    source_shapes_and_future_timestamps_are_rejected
    allocation_failure_cannot_create_a_reading
    fixed_workspace_and_borrowed_pixels_do_not_grow
    json_separates_expired_state_and_historical_fault)
    add_test(NAME "recognition.${scenario}" COMMAND recognition_tests "${scenario}")
endforeach()

set(ota_component "${CMAKE_CURRENT_LIST_DIR}/../../firmware/components/monitor_ota")
set(MONITOR_TEST_BUILD "$ENV{MONITOR_TEST_BUILD}" CACHE PATH "SDK application build used by OTA tests")
if(NOT MONITOR_TEST_BUILD)
    set(MONITOR_TEST_BUILD "${CMAKE_CURRENT_LIST_DIR}/../../firmware/build" CACHE PATH
        "SDK application build used by OTA tests" FORCE)
endif()
get_filename_component(ota_test_build "${MONITOR_TEST_BUILD}" ABSOLUTE)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ota_fixture.h"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/make_ota_fixture.py"
            "${ota_test_build}" "${CMAKE_CURRENT_BINARY_DIR}/ota_fixture.h"
    DEPENDS make_ota_fixture.py "${ota_test_build}/defender_monitor.bin"
            "${ota_test_build}/bootloader/bootloader.bin" "${ota_test_build}/partition_table/partition-table.bin"
            "${CMAKE_CURRENT_LIST_DIR}/../../tools/firmware_bundle.py")
add_executable(ota_tests "${ota_component}/monitor_ota.c" "${ota_component}/ota_boot.c"
    "${ota_component}/ota_selection.c" ota_tests.c
    "${MONITOR_IDF_PATH}/components/json/cJSON/cJSON.c" "${CMAKE_CURRENT_BINARY_DIR}/ota_fixture.h")
target_include_directories(ota_tests PRIVATE "${ota_component}/include" "${ota_component}"
    "${settings_component}/include" "${CMAKE_CURRENT_LIST_DIR}/../../firmware/components/monitor_build/include"
    "${MONITOR_IDF_PATH}/components/json/cJSON" "${CMAKE_CURRENT_BINARY_DIR}" fakes)
target_include_directories(ota_tests PRIVATE "${MONITOR_IDF_PATH}/components/bootloader_support/include"
    "${MONITOR_IDF_PATH}/components/esp_common/include")
target_link_libraries(ota_tests PRIVATE mbedcrypto)
set_target_properties(ota_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(ota_tests PRIVATE /W4 /WX)
else()
    target_compile_options(ota_tests PRIVATE -Wall -Wextra -Werror)
endif()
set(ota_scenarios
    upload_stream_verifies_copied_bytes_without_outbound_connection
    upload_mailbox_backpressure_consumes_no_extra_bytes
    upload_interruption_aborts_without_boot_selection
    upload_digest_failure_cannot_stage
    upload_pairing_revocation_aborts_writer
    upload_missing_sender_expires_without_flash
    selection_inactive_erasure_preserves_active_guard
    selection_active_record_or_index_change_changes_guard
    selection_initial_and_invalid_inputs_are_explicit
    pending_startup_cannot_start_staging
    malformed_json_or_source_cannot_queue_work
    wrong_image_identity_never_erases
    new_pairing_invalidates_completed_stage
    cancelling_completed_stage_removes_readiness
    valid_image_stages_only_inactive_slot
    full_first_buffer_stages_only_inactive_slot
    initial_body_read_failure_never_erases
    initial_body_timeout_continues_same_transfer
    mid_transfer_timeout_preserves_written_prefix
    repeated_initial_timeouts_expire_without_erasing
    repeated_mid_transfer_timeouts_abort_without_readiness
    cancellation_during_body_wait_never_erases
    pairing_revocation_during_body_wait_never_erases
    alternate_running_slot_preserves_confirmed_image
    unconfirmed_running_image_cannot_overwrite_fallback
    wrong_target_boot_or_generation_cannot_start_transfer
    incompatible_contract_table_or_bootloader_never_erases
    small_reply_and_unauthorized_owner_cannot_queue
    duplicate_and_overlapping_requests_do_not_restart_transfer
    tls_or_source_rejection_never_erases
    truncated_transfer_aborts_without_readiness
    bad_digest_aborts_without_native_finish
    native_validation_failure_is_not_staged
    corrupt_flash_readback_is_not_staged
    embedded_contract_must_match_authorized_metadata
    queued_target_change_prevents_flash_write
    queued_pairing_change_prevents_transfer
    queued_cancellation_never_connects
    pairing_revocation_aborts_transfer
    cancellation_aborts_transfer
    total_deadline_does_not_stage_partial_image)
list(APPEND ota_scenarios
    activation_rechecks_and_selects_only_verified_stage
    activation_corrupt_readback_never_selects
    activation_wrong_candidate_or_generation_never_selects
    activation_changed_selection_never_selects
    activation_revoked_pairing_never_selects
    activation_native_selection_failure_is_not_success
    activation_blocks_overlapping_mutations
    activation_accepted_before_wifi_loss_still_restarts)
foreach(scenario IN LISTS ota_scenarios)
    add_test(NAME "ota.${scenario}" COMMAND ota_tests "${scenario}")
endforeach()

add_executable(ota_boot_tests "${ota_component}/ota_boot.c" ota_boot_tests.c)
target_include_directories(ota_boot_tests PRIVATE "${ota_component}/include" "${ota_component}" fakes)
set_target_properties(ota_boot_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(ota_boot_tests PRIVATE /W4 /WX)
else()
    target_compile_options(ota_boot_tests PRIVATE -Wall -Wextra -Werror)
endif()
foreach(scenario
    stale_interval_requires_new_progress_window
    offline_local_progress_confirms_pending_candidate
    confirmed_initial_boot_does_not_rewrite_selection
    fallback_reports_rejected_build_after_local_progress
    unreadable_boot_metadata_never_confirms
    unknown_running_state_never_confirms
    failed_confirmation_write_rejects_candidate
    frozen_capture_never_confirms
    frozen_display_never_confirms
    stale_capture_never_confirms
    stale_display_never_confirms
    future_source_never_confirms
    worker_stall_never_confirms
    network_owner_stall_never_confirms
    inspection_owner_stall_never_confirms
    listener_starting_never_confirms
    uninitialized_services_never_confirms
    invalid_settings_or_unsettled_calibration_never_confirms
    confirmed_baseline_health_failure_stays_diagnostic)
    add_test(NAME "ota_boot.${scenario}" COMMAND ota_boot_tests "${scenario}")
endforeach()
