#include "monitor_calibration.h"
#include "calibration_profile.h"
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "monitor_preview.h"
#include "monitor_settings.h"
#include "nvs.h"
#include "nvs_flash.h"

#define REVISION_MAX 2147483646
typedef struct {
    bool initialized, has_profile, active, awaiting_frame, has_saved, save_blocked, operation_pending;
    uint32_t revision, camera_revision, saved_revision, selected_saved_revision;
    int exposure_max, alignment;
    int image_controls[5];
    esp_err_t storage_error, camera_error;
    char boot[33];
    char logical_id[33];
    uint8_t boot_id[16];
    monitor_camera_controls_t camera;
    monitor_calibration_profile_t profile, saved;
} calibration_state_t;
typedef enum { IDLE, PENDING, RUNNING, DONE, ABANDONED } job_state_t;
typedef struct {
    job_state_t state;
    monitor_calibration_command_t command;
    uint32_t expected_revision, expected_saved_revision, access_revision;
    char boot[33];
    monitor_calibration_profile_t profile;
    monitor_camera_controls_t camera;
    int alignment;
    bool accepted, saved;
    const char *reason;
} calibration_job_t;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static calibration_state_t s_state;
static calibration_job_t s_job;
/* Fixed PSRAM workspaces, used only by the camera/storage owner. */
static char *s_record, *s_verify;

static calibration_state_t snapshot(void)
{
    portENTER_CRITICAL(&s_lock);
    calibration_state_t state = s_state;
    state.operation_pending = s_job.state == PENDING || s_job.state == RUNNING || s_job.state == ABANDONED;
    if (state.operation_pending && (s_job.command == MONITOR_CAL_CAMERA || s_job.command == MONITOR_CAL_APPLY)) {
        state.active = false; state.awaiting_frame = true;
    }
    portEXIT_CRITICAL(&s_lock);
    return state;
}

static const char *state_name(const calibration_state_t *state)
{
    if (!state->initialized) return "not_ready";
    if (state->camera_error == ESP_ERR_NOT_SUPPORTED) return "incompatible";
    if (state->camera_error != ESP_OK) return "camera_error";
    if (state->active) return "active";
    if (state->awaiting_frame) return "settling";
    return "uncalibrated";
}

static size_t response(const calibration_state_t *state, bool saved_profile,
                        bool confirmed, bool accepted, bool saved,
                        const char *reason, char *output, size_t capacity)
{
    if (output == NULL || capacity == 0) return 0;
    const bool uncertain_save = strcmp(reason, "save_unconfirmed") == 0;
    if (uncertain_save) confirmed = false;
    const int prefix = snprintf(output, capacity,
        "{\"confirmed\":%s,\"accepted\":%s,\"saved\":%s,\"applied\":%s,\"reason\":\"%s\","
        "\"boot_id\":\"%s\",\"logical_id\":\"%s\",\"revision\":%u,\"saved_revision\":%u,\"selected_saved_revision\":%u,"
        "\"profile_source\":\"%s\",\"state\":\"%s\","
        "\"camera_revision\":%u,\"camera_error\":%d,\"storage_error\":%d,\"save_blocked\":%s,"
        "\"operation_pending\":%s,\"alignment\":%d,\"exposure_max\":%d,\"image_controls\":[%d,%d,%d,%d,%d],\"camera\":{\"auto_exposure\":%s,"
        "\"auto_gain\":%s,\"auto_white_balance\":%s,\"exposure_code\":%d,\"gain_code\":%d},\"profile\":",
        confirmed ? "true" : "false", uncertain_save ? "true" : !confirmed ? "null" : accepted ? "true" : "false",
        !confirmed ? "null" : saved ? "true" : "false", !confirmed && !uncertain_save ? "null" :
        state->active && (!saved_profile || (state->has_saved && state->selected_saved_revision == state->saved_revision)) ? "true" : "false",
        reason, state->boot, state->logical_id, (unsigned)state->revision, (unsigned)state->saved_revision,
        (unsigned)state->selected_saved_revision, saved_profile ? "saved" : "selected", state_name(state),
        (unsigned)state->camera_revision, (int)state->camera_error, (int)state->storage_error,
        state->save_blocked ? "true" : "false", state->operation_pending ? "true" : "false", state->alignment, state->exposure_max,
        state->image_controls[0], state->image_controls[1], state->image_controls[2], state->image_controls[3], state->image_controls[4],
        state->camera.auto_exposure ? "true" : "false", state->camera.auto_gain ? "true" : "false",
        state->camera.auto_white_balance ? "true" : "false", state->camera.exposure_code, state->camera.gain_code);
    if (prefix < 0 || (size_t)prefix >= capacity) return 0;
    size_t used = (size_t)prefix;
    const bool present = saved_profile ? state->has_saved : state->has_profile;
    if (present) {
        const size_t count = monitor_calibration_profile_encode(saved_profile ? &state->saved : &state->profile,
                                                               output + used, capacity - used);
        if (count == 0) return 0;
        used += count;
    } else {
        if (capacity - used < 5) return 0;
        memcpy(output + used, "null", 4); used += 4;
    }
    if (capacity - used < 2) return 0;
    output[used++] = '}'; output[used] = 0;
    return used;
}

size_t monitor_calibration_summary(char *output, size_t capacity)
{
    const calibration_state_t state = snapshot();
    const int count = snprintf(output, capacity,
        "{\"state\":\"%s\",\"revision\":%u,\"camera_revision\":%u,\"saved_revision\":%u,"
        "\"alignment\":%d,\"camera_error\":%d,\"storage_error\":%d}",
        state_name(&state), (unsigned)state.revision, (unsigned)state.camera_revision,
        (unsigned)state.saved_revision, state.alignment, (int)state.camera_error, (int)state.storage_error);
    return count >= 0 && (size_t)count < capacity ? (size_t)count : 0;
}

bool monitor_calibration_boot_ready(void)
{
    portENTER_CRITICAL(&s_lock);
    const bool ready = s_state.initialized && !s_state.awaiting_frame && s_job.state == IDLE &&
        (s_state.camera_error == ESP_OK || s_state.camera_error == ESP_ERR_NOT_SUPPORTED) &&
        (s_state.storage_error == ESP_OK || s_state.storage_error == ESP_ERR_NVS_NOT_FOUND ||
         s_state.storage_error == ESP_ERR_INVALID_RESPONSE);
    portEXIT_CRITICAL(&s_lock); return ready;
}

static void current_camera(calibration_state_t *state)
{
    monitor_camera_status_t camera;
    monitor_camera_settings_t settings;
    monitor_camera_get_status(&camera);
    memcpy(state->boot_id, camera.boot_id, sizeof(state->boot_id));
    state->camera_revision = camera.controls_revision;
    if (monitor_camera_get_settings(&settings) == ESP_OK) {
        const int context[] = {settings.hmirror, settings.vflip, settings.brightness, settings.contrast, settings.saturation};
        memcpy(state->image_controls, context, sizeof(context));
        state->camera = (monitor_camera_controls_t){settings.auto_exposure, settings.auto_gain,
            settings.auto_white_balance, settings.exposure_control_value, settings.gain_control_value};
    }
    if (!camera.ready || !camera.controls_valid) state->camera_error = ESP_ERR_INVALID_STATE;
}

static bool image_context_matches(const monitor_calibration_profile_t *profile, const calibration_state_t *state)
{
    if (state->logical_id[0] == 0 || strcmp(profile->device_identity, state->logical_id) != 0) return false;
    for (unsigned i = 0; i < 5; ++i)
        if (profile->image_controls[i] != state->image_controls[i]) return false;
    return true;
}

static bool read_saved(calibration_state_t *state)
{
    nvs_handle_t handle;
    esp_err_t error = nvs_open_from_partition("monitor_cal", "calibration", NVS_READONLY, &handle);
    size_t length = MONITOR_CALIBRATION_JSON_MAX;
    if (error == ESP_OK) {
        error = nvs_get_blob(handle, "profile", s_record, &length);
        nvs_close(handle);
    }
    if (error == ESP_ERR_NVS_NOT_FOUND) return true;
    if (error != ESP_OK || length == 0 || length > MONITOR_CALIBRATION_JSON_MAX) {
        state->storage_error = error == ESP_OK ? ESP_ERR_INVALID_RESPONSE : error; return false;
    }
    cJSON *root = calibration_json_parse(s_record, length);
    static const char *const keys[] = {"version", "revision", "profile"};
    int version, revision;
    const char *reason;
    const bool valid = calibration_keys(root, keys, 3) &&
        calibration_integer(cJSON_GetObjectItemCaseSensitive(root, "version"), 1, 1, &version) &&
        calibration_integer(cJSON_GetObjectItemCaseSensitive(root, "revision"), 1, REVISION_MAX, &revision) &&
        calibration_profile_object(cJSON_GetObjectItemCaseSensitive(root, "profile"), 65535, &state->saved, &reason);
    cJSON_Delete(root);
    if (!valid) { state->storage_error = ESP_ERR_INVALID_RESPONSE; return false; }
    state->has_saved = true; state->saved_revision = (uint32_t)revision;
    return true;
}

void monitor_calibration_init(void)
{
    if (s_state.initialized) return;
    calibration_state_t state = {.initialized = true, .alignment = -1};
    monitor_settings_get_identity(state.logical_id);
    monitor_camera_status_t camera;
    monitor_camera_get_status(&camera);
    static const char hex[] = "0123456789abcdef";
    for (unsigned i = 0; i < 16; ++i) {
        state.boot[2 * i] = hex[camera.boot_id[i] >> 4];
        state.boot[2 * i + 1] = hex[camera.boot_id[i] & 15];
    }
    state.camera_error = monitor_camera_exposure_limit(&state.exposure_max);
    current_camera(&state);
    s_record = heap_caps_malloc(MONITOR_CALIBRATION_JSON_MAX + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_verify = heap_caps_malloc(MONITOR_CALIBRATION_JSON_MAX + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_record == NULL || s_verify == NULL) {
        heap_caps_free(s_record); heap_caps_free(s_verify); s_record = s_verify = NULL;
    }
    state.storage_error = s_record == NULL || s_verify == NULL ? ESP_ERR_NO_MEM :
                          nvs_flash_init_partition("monitor_cal");
    state.save_blocked = state.storage_error != ESP_OK || !read_saved(&state);
    if (state.has_saved) {
        state.profile = state.saved; state.has_profile = true; state.revision = 1;
        state.selected_saved_revision = state.saved_revision;
        state.camera_error = image_context_matches(&state.profile, &state) ?
                             monitor_camera_apply_controls(&state.profile.camera) : ESP_ERR_NOT_SUPPORTED;
        state.awaiting_frame = state.camera_error == ESP_OK;
        current_camera(&state);
    }
    s_state = state;
    monitor_preview_set_calibration(state.awaiting_frame ? "CALIBRATION SETTLING" : "UNCALIBRATED");
}

static bool save_profile(calibration_state_t *state)
{
    const int prefix = snprintf(s_record, MONITOR_CALIBRATION_JSON_MAX + 1,
        "{\"version\":1,\"revision\":%u,\"profile\":", (unsigned)(state->saved_revision + 1));
    if (prefix <= 0) return false;
    const size_t count = monitor_calibration_profile_encode(&state->profile, s_record + prefix,
        MONITOR_CALIBRATION_JSON_MAX - (size_t)prefix);
    if (count == 0) return false;
    const size_t length = (size_t)prefix + count + 1;
    s_record[length - 1] = '}'; s_record[length] = 0;
    nvs_handle_t handle;
    esp_err_t error = nvs_open_from_partition("monitor_cal", "calibration", NVS_READWRITE, &handle);
    if (error == ESP_OK) {
        error = nvs_set_blob(handle, "profile", s_record, length);
        if (error == ESP_OK) error = nvs_commit(handle);
        size_t actual = MONITOR_CALIBRATION_JSON_MAX;
        if (error == ESP_OK) error = nvs_get_blob(handle, "profile", s_verify, &actual);
        if (error == ESP_OK && (actual != length || memcmp(s_record, s_verify, length) != 0))
            error = ESP_ERR_INVALID_RESPONSE;
        nvs_close(handle);
    }
    if (error != ESP_OK) {
        state->storage_error = error; state->save_blocked = true; return false;
    }
    state->saved = state->profile; state->has_saved = true; ++state->saved_revision;
    state->selected_saved_revision = state->saved_revision;
    return true;
}

static bool same_profile(const monitor_calibration_profile_t *a, const monitor_calibration_profile_t *b)
{
    if (strcmp(a->geometry, b->geometry) != 0 || strcmp(a->device_identity, b->device_identity) != 0 ||
        a->camera.auto_exposure != b->camera.auto_exposure ||
        a->camera.auto_gain != b->camera.auto_gain || a->camera.auto_white_balance != b->camera.auto_white_balance ||
        a->camera.exposure_code != b->camera.exposure_code || a->camera.gain_code != b->camera.gain_code) return false;
    for (unsigned i = 0; i < 5; ++i) if (a->image_controls[i] != b->image_controls[i]) return false;
    const monitor_panel_rect_t first[] = {a->digits[0], a->digits[1], a->digits[2], a->status_led, a->water_quality_led};
    const monitor_panel_rect_t second[] = {b->digits[0], b->digits[1], b->digits[2], b->status_led, b->water_quality_led};
    for (unsigned i = 0; i < 5; ++i)
        if (first[i].x != second[i].x || first[i].y != second[i].y ||
            first[i].width != second[i].width || first[i].height != second[i].height) return false;
    for (unsigned digit = 0; digit < 3; ++digit) {
        if (a->digit_segments[digit].present != b->digit_segments[digit].present) return false;
        for (unsigned bar = 0; bar < 7; ++bar) if ((a->digit_segments[digit].present & (1U << bar)) != 0)
            for (unsigned v = 0; v < 4; ++v)
                if (a->digit_segments[digit].segment[bar].corner[v].x != b->digit_segments[digit].segment[bar].corner[v].x ||
                    a->digit_segments[digit].segment[bar].corner[v].y != b->digit_segments[digit].segment[bar].corner[v].y) return false;
    }
    return true;
}

void monitor_calibration_step(void)
{
    portENTER_CRITICAL(&s_lock);
    if (!s_state.initialized || s_job.state != PENDING) { portEXIT_CRITICAL(&s_lock); return; }
    s_job.state = RUNNING;
    calibration_job_t job = s_job;
    calibration_state_t state = s_state;
    portEXIT_CRITICAL(&s_lock);
    monitor_settings_get_identity(state.logical_id);
    job.reason = "revision_conflict";
    if (job.access_revision != 0 && job.access_revision != monitor_settings_access_revision())
        job.reason = "access_changed";
    else if (job.expected_revision == state.revision && strcmp(job.boot, state.boot) == 0) {
        job.reason = "ok";
        if (job.command == MONITOR_CAL_CAMERA || job.command == MONITOR_CAL_APPLY) {
            if (state.revision == REVISION_MAX) job.reason = "revision_exhausted";
            else if (job.command == MONITOR_CAL_APPLY && !image_context_matches(&job.profile, &state))
                job.reason = "incompatible_image_controls";
            else {
                (void)monitor_preview_set_alignment(NULL, NULL, NULL);
                state.alignment = -1;
                const bool restore_profile = state.has_profile && (state.active || state.awaiting_frame);
                const monitor_camera_controls_t *controls = job.command == MONITOR_CAL_APPLY ? &job.profile.camera : &job.camera;
                const esp_err_t error = monitor_camera_apply_controls(controls);
                state.active = false; state.awaiting_frame = false; state.camera_error = ESP_OK;
                current_camera(&state);
                if (error == ESP_OK) {
                    ++state.revision; job.accepted = true;
                    if (job.command == MONITOR_CAL_APPLY) {
                        state.profile = job.profile; state.has_profile = true; state.awaiting_frame = true;
                        state.selected_saved_revision = state.has_saved && same_profile(&state.profile, &state.saved) ? state.saved_revision : 0;
                    }
                } else {
                    job.reason = "camera_apply_failed";
                    state.awaiting_frame = restore_profile && state.camera_error == ESP_OK;
                }
                monitor_preview_set_calibration(state.awaiting_frame ? "CALIBRATION SETTLING" :
                    state.camera_error != ESP_OK ? "CAMERA SETTINGS ERROR" : "UNCALIBRATED");
            }
        } else if (job.command == MONITOR_CAL_ALIGN) {
            if (job.alignment >= 0 && !state.active) job.reason = "compatible_active_profile_required";
            else {
                static const char *const names[] = {"ALIGN DIGIT 1", "ALIGN DIGIT 2", "ALIGN DIGIT 3", "ALIGN STATUS LED", "ALIGN QUALITY LED"};
                const monitor_panel_rect_t boxes[] = {state.profile.digits[0], state.profile.digits[1],
                    state.profile.digits[2], state.profile.status_led, state.profile.water_quality_led};
                const monitor_panel_rect_t *box = job.alignment < 0 ? NULL : &boxes[job.alignment];
                const monitor_panel_segments_t *segments = job.alignment >= 0 && job.alignment < 3 &&
                    state.profile.digit_segments[job.alignment].present != 0 ? &state.profile.digit_segments[job.alignment] : NULL;
                if (monitor_preview_set_alignment(box, segments, job.alignment < 0 ? NULL : names[job.alignment]) == ESP_OK) {
                    state.alignment = job.alignment; job.accepted = true;
                } else job.reason = "alignment_unavailable";
            }
        } else if (job.command == MONITOR_CAL_SAVE) {
            if (!state.active) job.reason = "compatible_active_profile_required";
            else if (job.expected_saved_revision != state.saved_revision) job.reason = "saved_revision_conflict";
            else if (state.save_blocked || state.saved_revision == REVISION_MAX) job.reason = "storage_unavailable";
            else {
                job.accepted = true; job.saved = save_profile(&state);
                if (!job.saved) job.reason = "save_unconfirmed";
            }
        }
    }
    portENTER_CRITICAL(&s_lock);
    s_state = state;
    const bool abandoned = s_job.state == ABANDONED;
    s_job = job; s_job.state = abandoned ? IDLE : DONE;
    portEXIT_CRITICAL(&s_lock);
}

void monitor_calibration_observe(const monitor_camera_frame_t *frame)
{
    bool activated = false;
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    if (s_state.awaiting_frame && frame != NULL && frame->data != NULL &&
        frame->controls_revision == s_state.camera_revision && frame->capture_started_us > 0) {
        if (memcmp(frame->boot_id, s_state.boot_id, sizeof(s_state.boot_id)) == 0 &&
            frame->length == MONITOR_CAMERA_FRAME_BYTES && frame->width == MONITOR_CAMERA_WIDTH &&
            frame->height == MONITOR_CAMERA_HEIGHT && frame->format == MONITOR_CAMERA_RGB565 &&
            frame->sequence != 0 && now >= frame->capture_started_us &&
            now - frame->capture_started_us <= MONITOR_CAMERA_MAX_AGE_US) {
            s_state.awaiting_frame = false; s_state.active = true; activated = true;
        }
    }
    portEXIT_CRITICAL(&s_lock);
    if (activated) monitor_preview_set_calibration("PROFILE APPLIED");
}

bool monitor_calibration_for_frame(const monitor_camera_frame_t *frame,
                                    monitor_calibration_profile_t *profile, uint32_t *revision)
{
    if (frame == NULL || profile == NULL || revision == NULL || frame->data == NULL ||
        frame->length != MONITOR_CAMERA_FRAME_BYTES || frame->width != MONITOR_CAMERA_WIDTH ||
        frame->height != MONITOR_CAMERA_HEIGHT || frame->format != MONITOR_CAMERA_RGB565 ||
        frame->sequence == 0 || frame->capture_started_us <= 0) return false;
    const int64_t now = esp_timer_get_time();
    if (frame->capture_started_us > now || now - frame->capture_started_us > MONITOR_CAMERA_MAX_AGE_US)
        return false;
    const calibration_state_t state = snapshot();
    if (!state.active || !state.has_profile || state.awaiting_frame || state.camera_error != ESP_OK ||
        frame->controls_revision != state.camera_revision ||
        memcmp(frame->boot_id, state.boot_id, sizeof(state.boot_id)) != 0) return false;
    *profile = state.profile; *revision = state.revision; return true;
}

size_t monitor_calibration_request(monitor_calibration_command_t command,
                                   const char *input, size_t length, char *output, size_t capacity)
{
    return monitor_calibration_request_guarded(command, input, length, output, capacity, 0);
}

size_t monitor_calibration_request_guarded(monitor_calibration_command_t command,
                                           const char *input, size_t length, char *output, size_t capacity,
                                           uint32_t access_revision)
{
    calibration_state_t state = snapshot();
    monitor_settings_get_identity(state.logical_id);
    if (output == NULL || (command != MONITOR_CAL_STATUS && command != MONITOR_CAL_SAVED &&
                          capacity < MONITOR_CALIBRATION_REPLY_BYTES)) return 0;
    if (access_revision != 0 && access_revision != monitor_settings_access_revision())
        return response(&state, false, true, false, false, "access_changed", output, capacity);
    if (command == MONITOR_CAL_SAVED && (state.save_blocked || state.operation_pending))
        return response(&state, true, false, false, false,
                        state.operation_pending ? "operation_pending" : "saved_state_unconfirmed", output, capacity);
    if (command == MONITOR_CAL_STATUS || command == MONITOR_CAL_SAVED)
        return response(&state, command == MONITOR_CAL_SAVED, true, length == 0, false,
                        length == 0 ? "ok" : "unexpected_payload", output, capacity);
    if (!state.initialized || command < MONITOR_CAL_CAMERA || command > MONITOR_CAL_SAVE)
        return response(&state, false, true, false, false, "not_ready", output, capacity);
    calibration_job_t job = {.state = PENDING, .command = command, .alignment = -1, .access_revision = access_revision};
    cJSON *root = calibration_json_parse(input, length);
    const char *third = command == MONITOR_CAL_CAMERA ? "camera" : command == MONITOR_CAL_APPLY ? "profile" :
                        command == MONITOR_CAL_ALIGN ? "reference" : "expected_saved_revision";
    const char *keys[] = {"expected_boot_id", "expected_revision", third};
    const char *reason = "invalid_request";
    int revision, saved_revision;
    bool valid = calibration_keys(root, keys, 3) &&
        calibration_integer(cJSON_GetObjectItemCaseSensitive(root, "expected_revision"), 0, REVISION_MAX, &revision);
    const cJSON *boot = cJSON_GetObjectItemCaseSensitive(root, "expected_boot_id");
    valid = valid && cJSON_IsString(boot) && strlen(boot->valuestring) == 32;
    if (valid) {
        strcpy(job.boot, boot->valuestring); job.expected_revision = (uint32_t)revision;
        if (command == MONITOR_CAL_CAMERA)
            valid = calibration_controls(cJSON_GetObjectItemCaseSensitive(root, third), state.exposure_max, &job.camera);
        else if (command == MONITOR_CAL_APPLY)
            valid = calibration_profile_object(cJSON_GetObjectItemCaseSensitive(root, third), state.exposure_max, &job.profile, &reason);
        else if (command == MONITOR_CAL_ALIGN)
            valid = calibration_integer(cJSON_GetObjectItemCaseSensitive(root, third), -1, 4, &job.alignment);
        else {
            valid = calibration_integer(cJSON_GetObjectItemCaseSensitive(root, third), 0, REVISION_MAX, &saved_revision);
            if (valid) job.expected_saved_revision = (uint32_t)saved_revision;
        }
    }
    cJSON_Delete(root);
    if (!valid) return response(&state, false, true, false, false, reason, output, capacity);
    portENTER_CRITICAL(&s_lock);
    const bool available = s_job.state == IDLE;
    if (available) s_job = job;
    portEXIT_CRITICAL(&s_lock);
    if (!available) return response(&state, false, true, false, false, "busy", output, capacity);
    const int64_t deadline = esp_timer_get_time() + INT64_C(8000000);
    while (esp_timer_get_time() < deadline) {
        portENTER_CRITICAL(&s_lock);
        const bool done = s_job.state == DONE;
        if (done) { job = s_job; state = s_state; s_job.state = IDLE; }
        portEXIT_CRITICAL(&s_lock);
        if (done) return response(&state, false, true, job.accepted, job.saved, job.reason, output, capacity);
        vTaskDelay(1);
    }
    portENTER_CRITICAL(&s_lock);
    if (s_job.state == DONE) {
        job = s_job; state = s_state; s_job.state = IDLE;
        portEXIT_CRITICAL(&s_lock);
        return response(&state, false, true, job.accepted, job.saved, job.reason, output, capacity);
    }
    const bool cancelled = s_job.state == PENDING;
    s_job.state = cancelled ? IDLE : ABANDONED;
    state = s_state;
    state.operation_pending = !cancelled;
    portEXIT_CRITICAL(&s_lock);
    return response(&state, false, cancelled, false, false,
                    cancelled ? "request_expired" : "outcome_unconfirmed", output, capacity);
}
