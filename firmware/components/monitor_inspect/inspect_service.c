#include "inspect_service.h"
#include "monitor_recognition.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "monitor_calibration.h"

bool inspect_service_calibration(uint8_t operation, uint32_t id,
                                  const uint8_t *input, size_t length,
                                  inspect_sink_t sink, void *context,
                                  uint8_t scratch[INSPECT_PAYLOAD_MAX], uint32_t access_revision)
{
    if (operation < INSPECT_CAL_STATUS || operation > INSPECT_CAL_SAVED) return false;
    const size_t count = monitor_calibration_request_guarded(
        (monitor_calibration_command_t)(operation - INSPECT_CAL_STATUS),
        (const char *)input, length, (char *)scratch, INSPECT_PAYLOAD_MAX, access_revision);
    sink(context, INSPECT_RESPONSE, operation, count == 0 ? INSPECT_NOT_READY : INSPECT_OK,
         id, scratch, count);
    return true;
}

typedef enum { FREE, REQUESTED, COPYING, READY, SENDING, CANCELLED } image_state_t;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static monitor_camera_status_t s_capture;
static monitor_camera_settings_t s_settings;
static esp_err_t s_settings_error = ESP_ERR_INVALID_STATE;
static uint8_t *s_image;
static image_state_t s_state;
static monitor_camera_frame_t s_metadata;
static uint64_t s_after_sequence;

void inspect_hex_boot(char output[33], const uint8_t boot_id[16])
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < 16; ++i) {
        output[2 * i] = hex[boot_id[i] >> 4];
        output[2 * i + 1] = hex[boot_id[i] & 15];
    }
    output[32] = 0;
}

esp_err_t inspect_service_init(void)
{
    if (s_image != NULL) return ESP_ERR_INVALID_STATE;
    s_image = heap_caps_malloc(MONITOR_CAMERA_FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_image == NULL) return ESP_ERR_NO_MEM;
    monitor_camera_get_status(&s_capture);
    s_settings_error = monitor_camera_get_settings(&s_settings);
    return ESP_OK;
}

void inspect_service_status(monitor_camera_status_t *capture, monitor_camera_settings_t *settings,
                             esp_err_t *settings_error)
{
    portENTER_CRITICAL(&s_lock);
    *capture = s_capture; *settings = s_settings; *settings_error = s_settings_error;
    portEXIT_CRITICAL(&s_lock);
}

void inspect_service_publish(const monitor_camera_frame_t *frame)
{
    if (s_image == NULL) return;
    monitor_camera_status_t capture;
    monitor_camera_settings_t settings;
    monitor_camera_get_status(&capture);
    const esp_err_t error = monitor_camera_get_settings(&settings);
    portENTER_CRITICAL(&s_lock);
    s_capture = capture; s_settings = settings; s_settings_error = error;
    const bool copy = frame != NULL && frame->data != NULL && frame->length == MONITOR_CAMERA_FRAME_BYTES &&
                      frame->width == MONITOR_CAMERA_WIDTH && frame->height == MONITOR_CAMERA_HEIGHT &&
                      frame->format == MONITOR_CAMERA_RGB565 && frame->sequence > s_after_sequence &&
                      s_state == REQUESTED;
    if (copy) s_state = COPYING;
    portEXIT_CRITICAL(&s_lock);
    if (!copy) return;
    memcpy(s_image, frame->data, frame->length);
    portENTER_CRITICAL(&s_lock);
    if (s_state == COPYING) { s_metadata = *frame; s_metadata.data = NULL; s_state = READY; }
    else if (s_state == CANCELLED) s_state = FREE;
    portEXIT_CRITICAL(&s_lock);
}

void inspect_service_respond(uint8_t operation, uint32_t id, inspect_sink_t sink,
                             void *context, uint8_t scratch[INSPECT_PAYLOAD_MAX])
{
    if (operation == INSPECT_INFO || operation == INSPECT_OBSERVATION) {
        const size_t length = operation == INSPECT_INFO ? inspect_device_info((char *)scratch, INSPECT_PAYLOAD_MAX) :
                              monitor_recognition_json((char *)scratch, INSPECT_PAYLOAD_MAX);
        sink(context, INSPECT_RESPONSE, operation, length == 0 ? INSPECT_NOT_READY : INSPECT_OK, id, scratch, length);
        return;
    }
    if (operation != INSPECT_IMAGE) {
        sink(context, INSPECT_RESPONSE, operation, INSPECT_BAD_REQUEST, id, NULL, 0);
        return;
    }
    portENTER_CRITICAL(&s_lock);
    const bool ready = s_image != NULL && s_capture.ready && s_capture.controls_valid;
    const bool requested = ready && s_state == FREE;
    if (requested) { s_state = REQUESTED; s_after_sequence = s_capture.frames_delivered; }
    portEXIT_CRITICAL(&s_lock);
    if (!requested) {
        sink(context, INSPECT_RESPONSE, operation, ready ? INSPECT_BUSY : INSPECT_NOT_READY, id, NULL, 0);
        return;
    }
    const int64_t capture_deadline = esp_timer_get_time() + INT64_C(6000000);
    bool acquired = false;
    while (esp_timer_get_time() < capture_deadline) {
        portENTER_CRITICAL(&s_lock);
        if (s_state == READY) { s_state = SENDING; acquired = true; }
        portEXIT_CRITICAL(&s_lock);
        if (acquired) break;
        vTaskDelay(1);
    }
    if (!acquired) {
        portENTER_CRITICAL(&s_lock);
        s_state = s_state == COPYING ? CANCELLED : FREE;
        portEXIT_CRITICAL(&s_lock);
        sink(context, INSPECT_RESPONSE, operation, INSPECT_TIMEOUT, id, NULL, 0);
        return;
    }
    const monitor_camera_frame_t frame = s_metadata;
    char boot[33]; inspect_hex_boot(boot, frame.boot_id);
    const int64_t started = esp_timer_get_time();
    const int length = snprintf((char *)scratch, INSPECT_PAYLOAD_MAX,
        "{\"boot_id\":\"%s\",\"sequence\":%" PRIu64 ",\"source_us\":%" PRId64 ","
        "\"delivered_us\":%" PRId64 ",\"transfer_started_us\":%" PRId64 ","
        "\"width\":320,\"height\":240,\"format\":\"rgb565-msb\",\"bytes\":%u,"
        "\"coordinates\":\"native-sensor\",\"camera_revision\":%u}", boot, frame.sequence, frame.capture_started_us,
        frame.delivered_us, started, (unsigned)MONITOR_CAMERA_FRAME_BYTES, (unsigned)frame.controls_revision);
    bool ok = length > 0 && (size_t)length < INSPECT_PAYLOAD_MAX &&
              frame.capture_started_us > 0 && frame.capture_started_us <= started &&
              started - frame.capture_started_us <= MONITOR_CAMERA_MAX_AGE_US;
    if (ok) ok = sink(context, INSPECT_RESPONSE, operation, INSPECT_OK, id, scratch, (size_t)length);
    else sink(context, INSPECT_RESPONSE, operation, INSPECT_NOT_READY, id, NULL, 0);
    const int64_t deadline = started + INT64_C(8000000);
    for (size_t offset = 0; ok && offset < frame.length; ) {
        if (esp_timer_get_time() >= deadline) { ok = false; break; }
        const size_t bytes = frame.length - offset < 1024 ? frame.length - offset : 1024;
        for (size_t i = 0; i < 4; ++i) scratch[i] = (uint8_t)(offset >> (8 * i));
        memcpy(scratch + 4, s_image + offset, bytes);
        ok = sink(context, INSPECT_DATA, operation, INSPECT_OK, id, scratch, bytes + 4);
        offset += bytes;
    }
    if (ok && esp_timer_get_time() < deadline) {
        const uint32_t crc = inspect_crc32(s_image, frame.length);
        uint8_t checksum[4];
        for (size_t i = 0; i < 4; ++i) checksum[i] = (uint8_t)(crc >> (8 * i));
        if (esp_timer_get_time() < deadline) sink(context, INSPECT_END, operation, INSPECT_OK, id, checksum, 4);
    }
    portENTER_CRITICAL(&s_lock);
    s_state = FREE;
    portEXIT_CRITICAL(&s_lock);
}
