#include "fake_calibration.h"
#include "fake_sdk.h"
#include "monitor_calibration.h"
#include "monitor_preview.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

bool fake_calibration_schedule = true, fake_calibration_frames = true;
esp_err_t fake_calibration_init_error, fake_calibration_write_error, fake_calibration_commit_error;
unsigned fake_calibration_writes;
monitor_panel_segments_t fake_calibration_alignment_segments;
bool fake_calibration_revoke_before_step;
static uint32_t access_revision = 1;
void (*fake_calibration_after_step)(void);
void (*fake_calibration_before_step)(void);
static char saved[MONITOR_CALIBRATION_JSON_MAX + 1], pending[MONITOR_CALIBRATION_JSON_MAX + 1];
static unsigned critical;

void fake_calibration_seed(const char *json)
{
    assert(strlen(json) <= MONITOR_CALIBRATION_JSON_MAX); strcpy(saved, json);
}
const char *fake_calibration_stored(void) { return saved; }
esp_err_t nvs_flash_init_partition(const char *partition)
{
    assert(strcmp(partition, "monitor_cal") == 0); return fake_calibration_init_error;
}
esp_err_t nvs_open_from_partition(const char *partition, const char *space, nvs_open_mode_t mode, nvs_handle_t *handle)
{
    assert(strcmp(partition, "monitor_cal") == 0 && strcmp(space, "calibration") == 0);
    *handle = 1;
    return mode == NVS_READONLY && saved[0] == 0 ? ESP_ERR_NVS_NOT_FOUND : ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *data, size_t *length)
{
    assert(handle == 1 && strcmp(key, "profile") == 0);
    if (saved[0] == 0) return ESP_ERR_NVS_NOT_FOUND;
    const size_t size = strlen(saved);
    if (data != NULL && *length < size) return ESP_ERR_NVS_INVALID_LENGTH;
    if (data != NULL) memcpy(data, saved, size);
    *length = size; return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *data, size_t length)
{
    assert(handle == 1 && strcmp(key, "profile") == 0 && length <= MONITOR_CALIBRATION_JSON_MAX);
    ++fake_calibration_writes;
    if (fake_calibration_write_error != ESP_OK) return fake_calibration_write_error;
    memcpy(pending, data, length); pending[length] = 0; return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t handle)
{
    assert(handle == 1 && pending[0] != 0);
    if (fake_calibration_commit_error != ESP_OK) return fake_calibration_commit_error;
    strcpy(saved, pending); return ESP_OK;
}
void nvs_close(nvs_handle_t handle) { assert(handle == 1); memset(pending, 0, sizeof(pending)); }
void *heap_caps_malloc(size_t size, unsigned caps) { (void)caps; return calloc(1, size); }
void heap_caps_free(void *memory) { free(memory); }
void fake_enter_critical(portMUX_TYPE *lock) { (void)lock; assert(critical++ == 0); }
void fake_exit_critical(portMUX_TYPE *lock) { (void)lock; assert(critical-- == 1); }
void monitor_preview_set_calibration(const char *title) { assert(title != NULL); }
esp_err_t monitor_preview_set_alignment(const monitor_panel_rect_t *target,
                                       const monitor_panel_segments_t *segments, const char *title)
{
    memset(&fake_calibration_alignment_segments, 0, sizeof(fake_calibration_alignment_segments));
    if (segments != NULL) fake_calibration_alignment_segments = *segments;
    assert(target == NULL || title != NULL); return ESP_OK;
}
void monitor_settings_get_identity(char output[33])
{
    memcpy(output, "11111111111111111111111111111111", 33);
}
uint32_t monitor_settings_access_revision(void) { return access_revision; }
void vTaskDelay(unsigned ticks)
{
    assert(critical == 0);
    fake_sdk.now_us += (int64_t)ticks * 1000;
    if (!fake_calibration_schedule) return;
    if (fake_calibration_revoke_before_step) { ++access_revision; fake_calibration_revoke_before_step = false; }
    if (fake_calibration_before_step != NULL) {
        void (*hook)(void) = fake_calibration_before_step;
        fake_calibration_before_step = NULL; hook();
    }
    monitor_calibration_step();
    if (fake_calibration_after_step != NULL) {
        void (*hook)(void) = fake_calibration_after_step;
        fake_calibration_after_step = NULL; hook();
    }
    if (fake_calibration_frames) {
        fake_sdk_prepare_frame(fake_sdk.now_us - 1);
        monitor_camera_frame_t frame = {0};
        const esp_err_t result = monitor_camera_acquire(&frame);
        if (result == ESP_OK) {
            monitor_calibration_observe(&frame);
            assert(monitor_camera_release(&frame) == ESP_OK);
        } else monitor_calibration_observe(NULL);
    }
}
void fake_calibration_pump(unsigned count) { for (unsigned i = 0; i < count; ++i) vTaskDelay(1); }
