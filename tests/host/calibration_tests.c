#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "fake_calibration.h"
#include "fake_sdk.h"
#include "monitor_calibration.h"

#define PROFILE_JSON "{\"version\":1,\"hardware_profile\":\"" MONITOR_CALIBRATION_PROFILE "\"," \
    "\"coordinates\":\"native-sensor\",\"device_identity\":\"11111111111111111111111111111111\"," \
    "\"geometry\":\"fictional-panel-carrier\",\"image_controls\":[0,0,0,0,0],\"camera\":{" \
    "\"auto_exposure\":false,\"auto_gain\":false,\"auto_white_balance\":false,\"exposure_code\":100,\"gain_code\":2}," \
    "\"regions\":{\"digits\":[[220,40,30,50],[170,40,30,50],[120,40,30,50]]," \
    "\"status_led\":[220,140,12,12],\"water_quality_led\":[120,140,12,12]}}"
static char output[3072], request[MONITOR_CALIBRATION_JSON_MAX + 1];

static cJSON *status(void)
{
    assert(monitor_calibration_request(MONITOR_CAL_STATUS, NULL, 0, output, sizeof(output)) != 0);
    cJSON *result = cJSON_Parse(output); assert(result != NULL); return result;
}
static int integer(const cJSON *root, const char *key) { return cJSON_GetObjectItemCaseSensitive(root, key)->valueint; }
static bool flag(const cJSON *root, const char *key) { return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, key)); }
static void make_request(const char *field, const char *value)
{
    cJSON *state = status();
    const char *boot = cJSON_GetObjectItemCaseSensitive(state, "boot_id")->valuestring;
    const int count = snprintf(request, sizeof(request),
        "{\"expected_boot_id\":\"%s\",\"expected_revision\":%d,\"%s\":%s}",
        boot, integer(state, "revision"), field, value);
    assert(count > 0 && (size_t)count < sizeof(request)); cJSON_Delete(state);
}
static cJSON *perform(monitor_calibration_command_t command)
{
    assert(monitor_calibration_request(command, request, strlen(request), output, sizeof(output)) != 0);
    cJSON *result = cJSON_Parse(output); assert(result != NULL); return result;
}
static void apply(void)
{
    make_request("profile", PROFILE_JSON);
    cJSON *result = perform(MONITOR_CAL_APPLY);
    assert(flag(result, "accepted") && !flag(result, "applied")); cJSON_Delete(result);
    fake_calibration_pump(4);
    result = status(); assert(flag(result, "applied")); cJSON_Delete(result);
}
static void conflicting_caller(void)
{
    char reply[3072];
    assert(monitor_calibration_request(MONITOR_CAL_APPLY, request, strlen(request), reply, sizeof(reply)) != 0);
    cJSON *result = cJSON_Parse(reply); assert(result != NULL);
    assert(!flag(result, "accepted") && strcmp(cJSON_GetObjectItemCaseSensitive(result, "reason")->valuestring, "busy") == 0);
    cJSON_Delete(result);
}
static void pending_readback(void)
{
    char reply[3072];
    assert(monitor_calibration_request(MONITOR_CAL_STATUS, NULL, 0, reply, sizeof(reply)) != 0);
    cJSON *result = cJSON_Parse(reply); assert(result != NULL);
    assert(flag(result, "operation_pending") && !flag(result, "applied")); cJSON_Delete(result);
    assert(monitor_calibration_request(MONITOR_CAL_SAVED, NULL, 0, reply, sizeof(reply)) != 0);
    result = cJSON_Parse(reply); assert(result != NULL && !flag(result, "confirmed")); cJSON_Delete(result);
}

static monitor_calibration_profile_t segmented_profile(void)
{
    monitor_calibration_profile_t profile; const char *reason;
    assert(monitor_calibration_profile_decode(PROFILE_JSON, strlen(PROFILE_JSON), 1000, &profile, &reason));
    memset(profile.geometry, 'a', MONITOR_CALIBRATION_GEOMETRY_MAX); profile.geometry[MONITOR_CALIBRATION_GEOMETRY_MAX] = 0;
    static const monitor_panel_quad_t bars[] = {
        {.corner={{6,2},{24,2},{23,5},{5,5}}}, {.corner={{2,7},{5,7},{7,21},{4,21}}},
        {.corner={{5,25},{8,25},{10,40},{7,40}}}, {.corner={{10,43},{27,43},{26,46},{9,46}}},
        {.corner={{25,25},{28,25},{29,40},{26,40}}}, {.corner={{22,7},{25,7},{27,21},{24,21}}},
        {.corner={{8,22},{24,22},{25,24},{9,24}}},
    };
    profile.status_led.y = profile.water_quality_led.y = 40;
    for (unsigned digit = 0; digit < 3; ++digit) {
        profile.digits[digit].y = 140;
        profile.digit_segments[digit].present = 127;
        for (unsigned bar = 0; bar < 7; ++bar) for (unsigned v = 0; v < 4; ++v) {
            profile.digit_segments[digit].segment[bar].corner[v].x = (uint16_t)(profile.digits[digit].x + bars[bar].corner[v].x);
            profile.digit_segments[digit].segment[bar].corner[v].y = (uint16_t)(140 + bars[bar].corner[v].y);
        }
    }
    return profile;
}

static void apply_segmented(const monitor_calibration_profile_t *profile)
{
    char encoded[MONITOR_CALIBRATION_JSON_MAX + 1];
    assert(monitor_calibration_profile_encode(profile, encoded, sizeof(encoded)) != 0);
    make_request("profile", encoded);
    cJSON *result = perform(MONITOR_CAL_APPLY); assert(flag(result, "accepted")); cJSON_Delete(result);
    fake_calibration_pump(4);
    result = status(); assert(flag(result, "applied")); cJSON_Delete(result);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    const char *scenario = argv[1];
    fake_sdk_reset(); assert(monitor_camera_init() == ESP_OK);
    if (strcmp(scenario, "saved_profile_waits_for_current_frame_after_boot") == 0)
        fake_calibration_seed("{\"version\":1,\"revision\":7,\"profile\":" PROFILE_JSON "}");
    if (strcmp(scenario, "segment_profile_reloads_after_boot") == 0) {
        monitor_calibration_profile_t profile = segmented_profile();
        char encoded[MONITOR_CALIBRATION_JSON_MAX + 1], stored[MONITOR_CALIBRATION_JSON_MAX + 1];
        assert(monitor_calibration_profile_encode(&profile, encoded, sizeof(encoded)) != 0);
        const int count = snprintf(stored, sizeof(stored), "{\"version\":1,\"revision\":7,\"profile\":%s}", encoded);
        assert(count > 0 && (size_t)count < sizeof(stored)); fake_calibration_seed(stored);
    }
    if (strcmp(scenario, "corrupt_saved_data_cannot_be_silently_replaced") == 0) fake_calibration_seed("{broken}");
    if (strcmp(scenario, "incompatible_saved_image_context_is_not_applied") == 0) {
        cJSON *root = cJSON_Parse("{\"version\":1,\"revision\":7,\"profile\":" PROFILE_JSON "}"); assert(root != NULL);
        cJSON *profile = cJSON_GetObjectItemCaseSensitive(root, "profile");
        cJSON_SetNumberValue(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(profile, "image_controls"), 0), 1);
        char *encoded = cJSON_PrintUnformatted(root); assert(encoded != NULL);
        fake_calibration_seed(encoded); cJSON_free(encoded); cJSON_Delete(root);
    }
    if (strcmp(scenario, "storage_initialization_error_does_not_block_volatile_calibration") == 0)
        fake_calibration_init_error = ESP_FAIL;
    monitor_calibration_init();
    cJSON *result;
    if (strcmp(scenario, "recognition_receives_only_active_matching_frame_profiles") == 0) {
        monitor_camera_frame_t frame={0}; monitor_calibration_profile_t selected={0}; uint32_t revision=999;
        assert(!monitor_calibration_for_frame(&frame,&selected,&revision) && revision==999);
        apply(); fake_sdk_prepare_frame(fake_sdk.now_us);
        assert(monitor_camera_acquire(&frame)==ESP_OK);
        monitor_calibration_observe(&frame);
        assert(monitor_calibration_for_frame(&frame,&selected,&revision) && revision!=999);
        assert(selected.digits[0].x==220);
        ++frame.controls_revision; assert(!monitor_calibration_for_frame(&frame,&selected,&revision));
        --frame.controls_revision; frame.boot_id[0]^=1;
        assert(!monitor_calibration_for_frame(&frame,&selected,&revision)); frame.boot_id[0]^=1;
        fake_sdk.now_us+=1000001; assert(!monitor_calibration_for_frame(&frame,&selected,&revision));
        assert(monitor_camera_release(&frame)==ESP_OK);
    } else if (strcmp(scenario, "unconfigured_status_exposes_limits_without_storage_writes") == 0) {
        result = status(); assert(integer(result, "exposure_max") == 1000 && !flag(result, "applied"));
        assert(integer(result, "revision") == 0 && fake_calibration_writes == 0); cJSON_Delete(result);
    } else if (strcmp(scenario, "profile_application_and_alignment_use_confirmed_frames") == 0) {
        apply(); make_request("reference", "0"); result = perform(MONITOR_CAL_ALIGN);
        assert(flag(result, "accepted") && integer(result, "alignment") == 0); cJSON_Delete(result);
        make_request("reference", "4"); result = perform(MONITOR_CAL_ALIGN);
        assert(flag(result, "accepted") && integer(result, "alignment") == 4); cJSON_Delete(result);
    } else if (strcmp(scenario, "segment_geometry_round_trips_saves_and_selects_outlines") == 0) {
        monitor_calibration_profile_t profile = segmented_profile(), decoded; const char *reason;
        assert(monitor_calibration_profile_encode(&profile, output, sizeof(output)) != 0);
        char encoded[MONITOR_CALIBRATION_JSON_MAX + 1]; strcpy(encoded, output);
        assert(monitor_calibration_profile_decode(output, strlen(output), 1000, &decoded, &reason));
        assert(monitor_calibration_profile_encode(&decoded, output, sizeof(output)) != 0);
        assert(strcmp(encoded, output) == 0);
        apply_segmented(&profile);
        make_request("reference", "0"); result = perform(MONITOR_CAL_ALIGN);
        assert(flag(result, "accepted") && fake_calibration_alignment_segments.present == 127);
        for (unsigned bar = 0; bar < 7; ++bar) for (unsigned v = 0; v < 4; ++v) {
            assert(fake_calibration_alignment_segments.segment[bar].corner[v].x == profile.digit_segments[0].segment[bar].corner[v].x);
            assert(fake_calibration_alignment_segments.segment[bar].corner[v].y == profile.digit_segments[0].segment[bar].corner[v].y);
        }
        cJSON_Delete(result);
        make_request("expected_saved_revision", "0"); result = perform(MONITOR_CAL_SAVE);
        assert(flag(result, "saved")); cJSON_Delete(result);
        assert(strlen(fake_calibration_stored()) < MONITOR_CALIBRATION_JSON_MAX);
        assert(monitor_calibration_request(MONITOR_CAL_SAVED, NULL, 0, output, MONITOR_CALIBRATION_REPLY_BYTES) != 0);
        result = cJSON_Parse(output); assert(result != NULL);
        assert(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(result,"profile"),"digit_segments")) == 3);
        cJSON_Delete(result);
        profile.digit_segments[0].segment[0].corner[0].x += 1;
        apply_segmented(&profile); result = status();
        assert(integer(result,"saved_revision") == 1 && integer(result,"selected_saved_revision") == 0); cJSON_Delete(result);
    } else if (strcmp(scenario, "segment_profile_reloads_after_boot") == 0) {
        fake_calibration_pump(4); result = status(); assert(flag(result, "applied")); cJSON_Delete(result);
        make_request("reference", "2"); result = perform(MONITOR_CAL_ALIGN);
        assert(flag(result, "accepted") && fake_calibration_alignment_segments.present == 127); cJSON_Delete(result);
    } else if (strcmp(scenario, "invalid_segment_geometry_preserves_the_active_profile") == 0) {
        apply(); const unsigned calls = fake_sdk.control_calls;
        for (unsigned variant = 0; variant < 11; ++variant) {
            monitor_calibration_profile_t profile = segmented_profile(), sentinel = {0}; const char *reason;
            assert(monitor_calibration_profile_encode(&profile, output, sizeof(output)) != 0);
            cJSON *root = cJSON_Parse(output); assert(root != NULL);
            cJSON *digit = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "digit_segments"), 0);
            cJSON *quad = cJSON_GetArrayItem(digit, 0);
            if (variant == 0) cJSON_ReplaceItemInArray(quad, 1, cJSON_Duplicate(cJSON_GetArrayItem(quad, 0), true));
            if (variant == 1 || variant == 4)
                cJSON_SetNumberValue(cJSON_GetArrayItem(cJSON_GetArrayItem(quad, 0), 0), variant == 1 ? 319 : UINT16_MAX);
            if (variant == 2) cJSON_ReplaceItemInArray(digit, 1, cJSON_Duplicate(quad, true));
            if (variant == 3) cJSON_SetNumberValue(cJSON_GetArrayItem(cJSON_GetArrayItem(quad, 1), 1), 180);
            if (variant == 5) cJSON_DeleteItemFromArray(cJSON_GetObjectItemCaseSensitive(root, "digit_segments"), 2);
            if (variant == 6) cJSON_DeleteItemFromArray(digit, 6);
            if (variant == 7) cJSON_SetNumberValue(cJSON_GetArrayItem(cJSON_GetArrayItem(quad, 0), 0), 225.5);
            if (variant == 8) cJSON_AddItemToObject(root, "digit_segments", cJSON_CreateNull());
            if (variant == 9) cJSON_DeleteItemFromArray(quad, 3);
            if (variant == 10) cJSON_ReplaceItemInArray(quad, 0, cJSON_CreateString("not-a-point"));
            char *encoded = cJSON_PrintUnformatted(root); assert(encoded != NULL);
            strcpy(sentinel.geometry, "sentinel");
            assert(!monitor_calibration_profile_decode(encoded, strlen(encoded), 1000, &sentinel, &reason));
            assert(strcmp(sentinel.geometry, "sentinel") == 0);
            make_request("profile", encoded); result = perform(MONITOR_CAL_APPLY);
            assert(!flag(result, "accepted") && flag(result, "applied") && fake_sdk.control_calls == calls); cJSON_Delete(result);
            cJSON_free(encoded); cJSON_Delete(root);
        }
    } else if (strcmp(scenario, "unknown_segment_geometry_remains_unknown") == 0) {
        monitor_calibration_profile_t profile = segmented_profile(), decoded; const char *reason;
        profile.digit_segments[0].present = 3;
        const monitor_panel_quad_t original = profile.digit_segments[0].segment[0];
        for (unsigned v = 0; v < 4; ++v) profile.digit_segments[0].segment[0].corner[v] = original.corner[3 - v];
        profile.digit_segments[0].segment[1] = (monitor_panel_quad_t){.corner = {
            original.corner[3], original.corner[2],
            {(uint16_t)(original.corner[2].x - 1), (uint16_t)(original.corner[2].y + 2)},
            {(uint16_t)(original.corner[3].x - 1), (uint16_t)(original.corner[3].y + 2)}}};
        assert(monitor_calibration_profile_encode(&profile, output, sizeof(output)) != 0);
        assert(monitor_calibration_profile_decode(output, strlen(output), 1000, &decoded, &reason));
        assert(decoded.digit_segments[0].present == 3);
        assert(decoded.digit_segments[0].segment[2].corner[0].x == 0);
        apply_segmented(&decoded);
        make_request("reference", "0"); result = perform(MONITOR_CAL_ALIGN);
        assert(flag(result, "accepted") && fake_calibration_alignment_segments.present == 3); cJSON_Delete(result);
    } else if (strcmp(scenario, "invalid_replacement_preserves_the_active_profile") == 0) {
        apply(); const unsigned calls = fake_sdk.control_calls;
        make_request("profile", "null"); result = perform(MONITOR_CAL_APPLY);
        assert(!flag(result, "accepted") && flag(result, "applied") && integer(result, "revision") == 1);
        assert(fake_sdk.control_calls == calls); cJSON_Delete(result);
    } else if (strcmp(scenario, "wrong_boot_or_revision_cannot_change_controls") == 0) {
        strcpy(request, "{\"expected_boot_id\":\"00000000000000000000000000000000\",\"expected_revision\":0,\"profile\":" PROFILE_JSON "}");
        result = perform(MONITOR_CAL_APPLY); assert(!flag(result, "accepted") && fake_sdk.control_calls == 0); cJSON_Delete(result);
        apply(); make_request("profile", PROFILE_JSON);
        char *revision = strstr(request, "\"expected_revision\":1"); assert(revision != NULL); revision[20] = '0';
        const unsigned calls = fake_sdk.control_calls;
        result = perform(MONITOR_CAL_APPLY); assert(!flag(result, "accepted") && fake_sdk.control_calls == calls); cJSON_Delete(result);
    } else if (strcmp(scenario, "failed_camera_apply_preserves_profile_and_reconfirms_restore") == 0) {
        apply(); fake_sdk.fail_control_call = fake_sdk.control_calls + 4;
        make_request("profile", PROFILE_JSON); result = perform(MONITOR_CAL_APPLY);
        assert(!flag(result, "accepted") && integer(result, "revision") == 1); cJSON_Delete(result);
        fake_calibration_pump(4); result = status(); assert(flag(result, "applied")); cJSON_Delete(result);
    } else if (strcmp(scenario, "save_commits_and_reads_back_one_complete_record") == 0) {
        apply(); make_request("expected_saved_revision", "0"); result = perform(MONITOR_CAL_SAVE);
        assert(flag(result, "accepted") && flag(result, "saved") && integer(result, "saved_revision") == 1);
        assert(fake_calibration_writes == 1 && strstr(fake_calibration_stored(), "fictional-panel-carrier") != NULL); cJSON_Delete(result);
    } else if (strcmp(scenario, "failed_save_preserves_confirmed_state_and_blocks_retry") == 0) {
        apply(); fake_calibration_commit_error = ESP_FAIL;
        make_request("expected_saved_revision", "0"); result = perform(MONITOR_CAL_SAVE);
        assert(flag(result, "accepted") && !flag(result, "confirmed") && !flag(result, "saved") && flag(result, "save_blocked"));
        assert(integer(result, "saved_revision") == 0 && fake_calibration_stored()[0] == 0); cJSON_Delete(result);
        fake_calibration_commit_error = ESP_OK; result = perform(MONITOR_CAL_SAVE);
        assert(!flag(result, "accepted") && fake_calibration_writes == 1); cJSON_Delete(result);
    } else if (strcmp(scenario, "saved_profile_waits_for_current_frame_after_boot") == 0) {
        assert(!monitor_calibration_boot_ready());
        result = status(); assert(integer(result, "saved_revision") == 7 && !flag(result, "applied")); cJSON_Delete(result);
        fake_calibration_pump(4); result = status(); assert(flag(result, "applied") && fake_calibration_writes == 0); cJSON_Delete(result);
        assert(monitor_calibration_boot_ready());
    } else if (strcmp(scenario, "corrupt_saved_data_cannot_be_silently_replaced") == 0 ||
               strcmp(scenario, "storage_initialization_error_does_not_block_volatile_calibration") == 0) {
        assert(monitor_calibration_boot_ready() == (scenario[0] == 'c'));
        apply(); make_request("expected_saved_revision", "0"); result = perform(MONITOR_CAL_SAVE);
        assert(!flag(result, "accepted") && fake_calibration_writes == 0); cJSON_Delete(result);
        if (scenario[0] == 'c') assert(strcmp(fake_calibration_stored(), "{broken}") == 0);
    } else if (strcmp(scenario, "expired_queued_request_has_no_camera_or_storage_side_effects") == 0) {
        fake_calibration_schedule = false; make_request("profile", PROFILE_JSON); result = perform(MONITOR_CAL_APPLY);
        assert(flag(result, "confirmed") && !flag(result, "accepted") && fake_sdk.control_calls == 0); cJSON_Delete(result);
        fake_calibration_schedule = true; apply();
    } else if (strcmp(scenario, "another_caller_cannot_steal_a_completed_reply") == 0) {
        fake_calibration_after_step = conflicting_caller; apply();
    } else if (strcmp(scenario, "incompatible_saved_image_context_is_not_applied") == 0) {
        assert(monitor_calibration_boot_ready());
        result = status(); assert(!flag(result, "applied") && integer(result, "saved_revision") == 7);
        assert(fake_sdk.control_calls == 0 && fake_calibration_writes == 0);
        assert(strcmp(cJSON_GetObjectItemCaseSensitive(result, "state")->valuestring, "incompatible") == 0);
        cJSON_Delete(result);
    } else if (strcmp(scenario, "foreign_stale_or_wrong_generation_frames_cannot_confirm_profile") == 0) {
        fake_calibration_frames = false;
        make_request("profile", PROFILE_JSON); result = perform(MONITOR_CAL_APPLY);
        assert(flag(result, "accepted")); cJSON_Delete(result);
        monitor_camera_status_t camera; monitor_camera_get_status(&camera);
        monitor_camera_frame_t frame = {.data = fake_sdk.pixels, .length = MONITOR_CAMERA_FRAME_BYTES,
            .width = 320, .height = 240, .format = MONITOR_CAMERA_RGB565, .sequence = 1,
            .controls_revision = camera.controls_revision, .capture_started_us = fake_sdk.now_us - 1};
        monitor_calibration_observe(&frame);
        memcpy(frame.boot_id, camera.boot_id, sizeof(frame.boot_id));
        frame.capture_started_us = fake_sdk.now_us - MONITOR_CAMERA_MAX_AGE_US - 1;
        monitor_calibration_observe(&frame);
        frame.capture_started_us = fake_sdk.now_us - 1; --frame.controls_revision;
        monitor_calibration_observe(&frame);
        result = status(); assert(!flag(result, "applied")); cJSON_Delete(result);
        fake_calibration_frames = true; fake_calibration_pump(4);
        result = status(); assert(flag(result, "applied")); cJSON_Delete(result);
    } else if (strcmp(scenario, "manual_tuning_invalidates_alignment_and_preserves_saved_profile") == 0) {
        apply(); make_request("expected_saved_revision", "0"); result = perform(MONITOR_CAL_SAVE);
        assert(flag(result, "saved")); cJSON_Delete(result);
        make_request("reference", "0"); result = perform(MONITOR_CAL_ALIGN); assert(flag(result, "accepted")); cJSON_Delete(result);
        make_request("camera", "{\"auto_exposure\":false,\"auto_gain\":false,\"auto_white_balance\":false,\"exposure_code\":50,\"gain_code\":1}");
        result = perform(MONITOR_CAL_CAMERA);
        assert(flag(result, "accepted") && !flag(result, "applied") && integer(result, "alignment") == -1);
        assert(integer(result, "saved_revision") == 1); cJSON_Delete(result);
        assert(monitor_calibration_request(MONITOR_CAL_SAVED, NULL, 0, output, sizeof(output)) != 0);
        result = cJSON_Parse(output); assert(result != NULL && !flag(result, "applied"));
        const cJSON *profile = cJSON_GetObjectItemCaseSensitive(result, "profile");
        assert(integer(cJSON_GetObjectItemCaseSensitive(profile, "camera"), "exposure_code") == 100);
        cJSON_Delete(result);
    } else if (strcmp(scenario, "pending_work_cannot_look_like_final_applied_or_durable_state") == 0) {
        apply(); fake_calibration_before_step = pending_readback;
        make_request("profile", PROFILE_JSON); result = perform(MONITOR_CAL_APPLY);
        assert(flag(result, "accepted")); cJSON_Delete(result);
    } else if (strcmp(scenario, "pairing_revocation_prevents_a_queued_network_mutation") == 0) {
        make_request("profile", PROFILE_JSON);
        fake_calibration_revoke_before_step = true;
        assert(monitor_calibration_request_guarded(MONITOR_CAL_APPLY, request, strlen(request), output, sizeof(output), 1) != 0);
        result = cJSON_Parse(output); assert(result != NULL && !flag(result, "accepted"));
        assert(fake_sdk.control_calls == 0 && fake_calibration_writes == 0); cJSON_Delete(result);
    } else if (strcmp(scenario, "undersized_reply_buffer_cannot_start_a_mutation") == 0) {
        make_request("profile", PROFILE_JSON);
        assert(monitor_calibration_request(MONITOR_CAL_APPLY, request, strlen(request), output, 64) == 0);
        assert(fake_sdk.control_calls == 0 && fake_calibration_writes == 0);
    } else if (strcmp(scenario, "profile_for_other_device_is_rejected_before_camera_io") == 0) {
        cJSON *root = cJSON_Parse(PROFILE_JSON); assert(root != NULL);
        cJSON_ReplaceItemInObjectCaseSensitive(root, "device_identity", cJSON_CreateString("22222222222222222222222222222222"));
        char *encoded = cJSON_PrintUnformatted(root); assert(encoded != NULL);
        make_request("profile", encoded); cJSON_free(encoded); cJSON_Delete(root);
        result = perform(MONITOR_CAL_APPLY);
        assert(!flag(result, "accepted") && fake_sdk.control_calls == 0 && fake_calibration_writes == 0);
        cJSON_Delete(result);
    } else if (strcmp(scenario, "invalid_json_shapes_and_regions_preserve_output") == 0) {
        const char *bad[] = {"{}", "[]", "null", PROFILE_JSON "x", "{\"version\":1,\"version\":1}",
            "{\"geometry\\u0000extra\":\"fictional\"}", "[[[[[[[[[]]]]]]]]]"};
        for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
            monitor_calibration_profile_t profile = {0}; strcpy(profile.geometry, "sentinel"); const char *reason;
            assert(!monitor_calibration_profile_decode(bad[i], strlen(bad[i]), 1000, &profile, &reason));
            assert(strcmp(profile.geometry, "sentinel") == 0);
        }
        monitor_calibration_profile_t profile; const char *reason;
        assert(monitor_calibration_profile_decode(PROFILE_JSON, strlen(PROFILE_JSON), 1000, &profile, &reason));
        assert(monitor_calibration_profile_encode(&profile, output, sizeof(output)) != 0);
        assert(monitor_calibration_profile_decode(output, strlen(output), 1000, &profile, &reason));
        for (unsigned variant = 0; variant < 8; ++variant) {
            cJSON *root = cJSON_Parse(PROFILE_JSON); assert(root != NULL);
            cJSON *camera = cJSON_GetObjectItemCaseSensitive(root, "camera");
            cJSON *regions = cJSON_GetObjectItemCaseSensitive(root, "regions");
            cJSON *first = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(regions, "digits"), 0);
            if (variant == 0) cJSON_SetNumberValue(cJSON_GetArrayItem(first, 0), 319);
            if (variant == 1) {
                cJSON *led = cJSON_GetObjectItemCaseSensitive(regions, "status_led");
                cJSON_SetNumberValue(cJSON_GetArrayItem(led, 0), 225);
                cJSON_SetNumberValue(cJSON_GetArrayItem(led, 1), 45);
            }
            if (variant == 2) cJSON_SetNumberValue(cJSON_GetArrayItem(first, 0), 70);
            if (variant == 3) cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(camera, "exposure_code"), 1001);
            if (variant == 4) cJSON_ReplaceItemInObjectCaseSensitive(camera, "auto_gain", cJSON_CreateNumber(1));
            if (variant == 5) cJSON_AddItemToObject(camera, "gain_code", cJSON_CreateNumber(2));
            if (variant == 6) cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(root, "version"), 2);
            if (variant == 7) cJSON_SetNumberValue(cJSON_GetArrayItem(first, 2), 0);
            char *text = cJSON_PrintUnformatted(root); assert(text != NULL);
            strcpy(profile.geometry, "sentinel");
            assert(!monitor_calibration_profile_decode(text, strlen(text), 1000, &profile, &reason));
            assert(strcmp(profile.geometry, "sentinel") == 0);
            cJSON_free(text); cJSON_Delete(root);
        }
    } else { fprintf(stderr, "Unknown scenario: %s\n", scenario); return 2; }
    puts("passed"); return 0;
}
