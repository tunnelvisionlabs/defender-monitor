#include "fake_inspection.h"
#include "inspect_service.h"
#include "monitor_calibration.h"
#include "monitor_ota.h"
#include "freertos/FreeRTOS.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

int64_t fake_inspection_now, fake_inspection_age;
bool fake_inspection_publish, fake_inspection_malformed;
uint32_t fake_inspection_revision;
unsigned fake_inspection_calibration_calls;
unsigned fake_inspection_ota_calls;
bool fake_inspection_mutations_allowed = true;
unsigned fake_upload_begins, fake_upload_writes, fake_upload_aborts;
size_t fake_upload_bytes;
bool fake_upload_reject, fake_upload_backpressure;
esp_err_t monitor_ota_upload_begin(const char *id, size_t size, uint32_t revision)
{
    assert(strlen(id) == 32 && size >= 288 && revision == fake_inspection_revision);
    ++fake_upload_begins;
    return fake_upload_reject ? ESP_ERR_INVALID_STATE : ESP_OK;
}
esp_err_t monitor_ota_upload_write(const char *id, const uint8_t *bytes, size_t length, uint32_t revision)
{
    assert(id && revision == fake_inspection_revision && length <= MONITOR_OTA_UPLOAD_CHUNK);
    ++fake_upload_writes;
    if (fake_upload_backpressure) { fake_upload_backpressure = false; return ESP_ERR_NOT_FINISHED; }
    for (size_t i = 0; i < length; ++i) assert(bytes[i] == (uint8_t)(fake_upload_bytes + i));
    fake_upload_bytes += length;
    return ESP_OK;
}
esp_err_t monitor_ota_upload_finish(const char *id, uint32_t revision)
{
    assert(id && revision == fake_inspection_revision); return ESP_OK;
}
void monitor_ota_upload_abort(const char *id, uint32_t revision)
{
    assert(id && revision == fake_inspection_revision); ++fake_upload_aborts;
}
bool monitor_ota_mutations_allowed(void) { return fake_inspection_mutations_allowed; }
size_t fake_inspection_calibration_length;
uint8_t fake_inspection_calibration_input[3072];
void (*fake_inspection_wait_hook)(void);
static monitor_camera_status_t capture;
static uint8_t pixels[MONITOR_CAMERA_FRAME_BYTES];

void fake_inspection_reset(void)
{
    fake_inspection_now = 10000000; fake_inspection_age = 1000;
    fake_inspection_publish = true; fake_inspection_revision = 1;
    capture.ready = true; capture.frames_delivered = 1;
    capture.controls_valid = true; capture.controls_revision = 1;
    memset(capture.boot_id, 0x11, sizeof(capture.boot_id));
}
int64_t esp_timer_get_time(void) { return fake_inspection_now; }
void *heap_caps_malloc(size_t length, unsigned caps) { (void)caps; return calloc(length, 1); }
void heap_caps_free(void *pointer) { free(pointer); }
void fake_enter_critical(portMUX_TYPE *lock) { (void)lock; }
void fake_exit_critical(portMUX_TYPE *lock) { (void)lock; }
esp_err_t monitor_camera_get_status(monitor_camera_status_t *output) { *output = capture; return ESP_OK; }
esp_err_t monitor_camera_get_settings(monitor_camera_settings_t *output) { memset(output, 0, sizeof(*output)); return ESP_OK; }
uint32_t monitor_settings_access_revision(void) { return fake_inspection_revision; }
size_t monitor_ota_request(unsigned command, const char *input, size_t length,
                           char *output, size_t capacity, uint32_t access_revision)
{
    assert(command <= MONITOR_OTA_STAGE_UPLOAD && access_revision == fake_inspection_revision);
    ++fake_inspection_ota_calls;
    assert(length <= sizeof(fake_inspection_calibration_input));
    if (length) memcpy(fake_inspection_calibration_input, input, length);
    static const char reply[] = "{\"accepted\":true,\"state\":\"queued\"}";
    assert(capacity >= sizeof(reply)); memcpy(output, reply, sizeof(reply));
    return sizeof(reply) - 1;
}
size_t inspect_device_info(char *output, size_t capacity)
{
    static const char facts[] = "{\"fictional_sdk_facts\":true}";
    assert(capacity > sizeof(facts)); memcpy(output, facts, sizeof(facts)); return sizeof(facts) - 1;
}
size_t monitor_calibration_request_guarded(monitor_calibration_command_t command, const char *input,
                                           size_t length, char *output, size_t capacity, uint32_t access_revision)
{
    (void)command;
    assert(access_revision == fake_inspection_revision);
    ++fake_inspection_calibration_calls;
    assert(length <= sizeof(fake_inspection_calibration_input));
    fake_inspection_calibration_length = length;
    memcpy(fake_inspection_calibration_input, input, length);
    static const char reply[] = "{\"confirmed\":true,\"accepted\":true}";
    assert(capacity >= sizeof(reply)); memcpy(output, reply, sizeof(reply));
    return sizeof(reply) - 1;
}
void vTaskDelay(unsigned ticks)
{
    fake_inspection_now += (int64_t)ticks * 1000;
    if (fake_inspection_wait_hook != NULL) {
        void (*hook)(void) = fake_inspection_wait_hook;
        fake_inspection_wait_hook = NULL; hook();
    }
    if (!fake_inspection_publish) return;
    for (size_t i = 0; i < sizeof(pixels); ++i) pixels[i] = (uint8_t)i;
    ++capture.frames_delivered;
    monitor_camera_frame_t frame = {.data = pixels, .length = sizeof(pixels), .width = 320, .height = 240,
        .sequence = capture.frames_delivered, .capture_started_us = fake_inspection_now - fake_inspection_age,
        .delivered_us = fake_inspection_now, .format = MONITOR_CAMERA_RGB565};
    frame.controls_revision = capture.controls_revision;
    memcpy(frame.boot_id, capture.boot_id, sizeof(frame.boot_id));
    if (fake_inspection_malformed) frame.length = 1;
    inspect_service_publish(&frame);
    /* The camera's original SDK-owned bytes are immediately reused. */
    memset(pixels, 0xdd, sizeof(pixels));
}
