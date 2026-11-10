#include "monitor_inspect.h"
#include "inspect_protocol.h"
#include "settings_transfer.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "driver/usb_serial_jtag.h"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_psram.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "monitor_build.h"
#include "monitor_preview.h"
#include "monitor_wifi.h"

typedef enum { FREE, REQUESTED, COPYING, READY, SENDING, CANCELLED } image_state_t;
typedef struct { uint16_t length; char text[254]; } diagnostic_t;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_initialized;
static monitor_camera_status_t s_capture;
static monitor_camera_settings_t s_settings;
static esp_err_t s_settings_error = ESP_ERR_INVALID_STATE;
static uint8_t *s_image;
static image_state_t s_image_state;
static monitor_camera_frame_t s_image_metadata;
static QueueHandle_t s_diagnostics;
static inspect_packet_t s_rx_packet, s_tx_packet;
static uint8_t s_rx_wire[INSPECT_WIRE_MAX], s_tx_wire[INSPECT_WIRE_MAX + 1];
static uint32_t s_flash_bytes;
static esp_chip_info_t s_chip;
static settings_transfer_t *s_upload;

static int diagnostic_printf(const char *format, va_list args)
{
    diagnostic_t item;
    const int length = vsnprintf(item.text, sizeof(item.text), format, args);
    if (length > 0) {
        item.length = (uint16_t)((size_t)length < sizeof(item.text) ?
                                (size_t)length : sizeof(item.text) - 1);
        /* Drop diagnostics under backpressure; never block camera or SDK work. */
        xQueueSend(s_diagnostics, &item, 0);
    }
    return length;
}

static bool send_packet(uint8_t type, uint8_t operation, uint8_t status,
                        uint32_t request_id, const void *data, size_t length)
{
    if (length > INSPECT_PAYLOAD_MAX) return false;
    s_tx_packet.type = type;
    s_tx_packet.operation = operation;
    s_tx_packet.status = status;
    s_tx_packet.request_id = request_id;
    s_tx_packet.length = length;
    if (data != NULL && data != s_tx_packet.payload) memcpy(s_tx_packet.payload, data, length);
    const size_t encoded = inspect_encode(&s_tx_packet, s_tx_wire + 1, sizeof(s_tx_wire) - 1);
    if (encoded == 0) return false;
    /* Discard any unframed ROM/startup output before the first response too. */
    s_tx_wire[0] = 0;
    const size_t bytes = encoded + 1;
    size_t sent = 0;
    const int64_t deadline = esp_timer_get_time() + INT64_C(200000);
    while (sent < bytes && esp_timer_get_time() < deadline) {
        /* SDK writes enqueue the complete supplied span, not a partial span.
         * Keep every enqueue below the ring capacity even for a large frame. */
        const size_t chunk = bytes - sent < 256 ? bytes - sent : 256;
        const int written = usb_serial_jtag_write_bytes(s_tx_wire + sent, chunk,
                                                        pdMS_TO_TICKS(20));
        if (written < 0) return false;
        sent += (size_t)written;
        if (written == 0) vTaskDelay(1);
    }
    return sent == bytes;
}

static void hex_boot(char output[33], const uint8_t boot_id[16])
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < 16; ++i) {
        output[2 * i] = hex[boot_id[i] >> 4];
        output[2 * i + 1] = hex[boot_id[i] & 15];
    }
    output[32] = '\0';
}

static bool boot_metadata(char digest[65], const esp_partition_t **boot,
                          const esp_partition_t *running, const char **state)
{
    const esp_partition_t *data = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                                          ESP_PARTITION_SUBTYPE_DATA_OTA, NULL);
    uint8_t before[32], after[32];
    *state = "unavailable";
    digest[0] = '\0';
    if (data == NULL || esp_partition_get_sha256(data, before) != ESP_OK) return false;
    *boot = esp_ota_get_boot_partition();
    esp_ota_img_states_t ota_state;
    if (running != NULL && esp_ota_get_state_partition(running, &ota_state) == ESP_OK) {
        switch (ota_state) {
        case ESP_OTA_IMG_NEW: *state = "new"; break;
        case ESP_OTA_IMG_PENDING_VERIFY: *state = "pending_verify"; break;
        case ESP_OTA_IMG_VALID: *state = "valid"; break;
        case ESP_OTA_IMG_INVALID: *state = "invalid"; break;
        case ESP_OTA_IMG_ABORTED: *state = "aborted"; break;
        case ESP_OTA_IMG_UNDEFINED: *state = "undefined"; break;
        default: break;
        }
    }
    if (esp_partition_get_sha256(data, after) != ESP_OK || memcmp(before, after, 32) != 0) return false;
    for (size_t i = 0; i < 32; ++i) snprintf(digest + 2 * i, 3, "%02x", after[i]);
    return true;
}

static void inspect_info(uint32_t request_id)
{
    monitor_camera_status_t capture;
    monitor_camera_settings_t settings;
    esp_err_t settings_error;
    portENTER_CRITICAL(&s_lock);
    capture = s_capture;
    settings = s_settings;
    settings_error = s_settings_error;
    portEXIT_CRITICAL(&s_lock);
    monitor_preview_status_t preview = {0};
    monitor_preview_get_status(&preview);
    const esp_app_desc_t *app = esp_app_get_description();
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *boot_partition = NULL;
    const char *ota_state;
    char otadata_hash[65];
    const bool boot_stable = boot_metadata(otadata_hash, &boot_partition, running, &ota_state);
    char elf[65], boot[33];
    monitor_build_elf_sha256(elf);
    hex_boot(boot, capture.boot_id);
    const int64_t now = esp_timer_get_time();
    const int64_t age = capture.frames_delivered == 0 ? -1 : now - capture.last_capture_started_us;
    char network[512];
    if (monitor_wifi_status_json(network, sizeof(network)) == 0) strcpy(network, "null");
    const int length = snprintf((char *)s_tx_packet.payload, sizeof(s_tx_packet.payload),
        "{\"protocol\":1,\"project\":\"%s\",\"version\":\"%s\",\"idf\":\"%s\","
        "\"elf_sha256\":\"%s\",\"contract\":%s,\"boot_id\":\"%s\",\"uptime_us\":%" PRId64 ","
        "\"chip\":{\"model\":%d,\"revision\":%u,\"flash_bytes\":%" PRIu32 ",\"psram_bytes\":%u},"
        "\"running_partition\":{\"label\":\"%s\",\"offset\":%" PRIu32 ",\"size\":%" PRIu32 "},"
        "\"boot_selection\":{\"stable\":%s,\"offset\":%" PRIu32 ",\"ota_state\":\"%s\",\"otadata_sha256\":\"%s\"},"
        "\"capture\":{\"ready\":%s,\"sensor_pid\":%u,\"frames\":%" PRIu64 ",\"failures\":%" PRIu64 ","
        "\"source_us\":%" PRId64 ",\"source_age_us\":%" PRId64 ",\"error\":%d},"
        "\"camera_settings\":{\"valid\":%s,\"source\":\"driver_control_state\","
        "\"format\":\"rgb565-msb\",\"width\":320,\"height\":240,\"xclk_hz\":20000000,"
        "\"hmirror\":%d,\"vflip\":%d,\"brightness\":%d,\"contrast\":%d,\"saturation\":%d,"
        "\"auto_exposure\":%d,\"auto_gain\":%d,\"auto_white_balance\":%d,"
        "\"exposure_control_value\":%d,\"gain_control_value\":%d},"
        "\"preview\":{\"ready\":%s,\"rendered\":%" PRIu64 ",\"state\":%d,\"pending\":%s},"
        "\"calibration\":\"not_implemented\",\"network\":%s,"
        "\"free_internal\":%u,\"free_psram\":%u}",
        app->project_name, app->version, app->idf_ver, elf, monitor_build_contract(), boot, now,
        (int)s_chip.model, (unsigned)s_chip.revision, s_flash_bytes, (unsigned)esp_psram_get_size(),
        running == NULL ? "unknown" : running->label, running == NULL ? 0 : running->address,
        running == NULL ? 0 : running->size,
        boot_stable ? "true" : "false", boot_partition == NULL ? 0 : boot_partition->address,
        ota_state, otadata_hash,
        capture.ready ? "true" : "false", capture.sensor_pid, capture.frames_delivered,
        capture.acquisition_failures, capture.last_capture_started_us, age, (int)capture.last_error,
        settings_error == ESP_OK ? "true" : "false", settings.hmirror, settings.vflip,
        settings.brightness, settings.contrast, settings.saturation, settings.auto_exposure,
        settings.auto_gain, settings.auto_white_balance, settings.exposure_control_value,
        settings.gain_control_value, preview.display_ready ? "true" : "false", preview.rendered,
        (int)preview.state, preview.transfer_pending ? "true" : "false",
        network,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    if (length < 0 || (size_t)length >= sizeof(s_tx_packet.payload)) {
        send_packet(INSPECT_RESPONSE, INSPECT_INFO, INSPECT_NOT_READY, request_id, NULL, 0);
        return;
    }
    send_packet(INSPECT_RESPONSE, INSPECT_INFO, INSPECT_OK, request_id,
                s_tx_packet.payload, (size_t)length);
}

static void inspect_image(uint32_t request_id)
{
    portENTER_CRITICAL(&s_lock);
    const bool requested = s_capture.ready && s_image_state == FREE;
    if (requested) s_image_state = REQUESTED;
    const bool camera_ready = s_capture.ready;
    portEXIT_CRITICAL(&s_lock);
    if (!requested) {
        send_packet(INSPECT_RESPONSE, INSPECT_IMAGE, camera_ready ? INSPECT_BUSY : INSPECT_NOT_READY,
                    request_id, NULL, 0);
        return;
    }
    const int64_t capture_deadline = esp_timer_get_time() + INT64_C(6000000);
    bool have_image = false;
    while (esp_timer_get_time() < capture_deadline) {
        portENTER_CRITICAL(&s_lock);
        if (s_image_state == READY) {
            s_image_state = SENDING;
            have_image = true;
        }
        portEXIT_CRITICAL(&s_lock);
        if (have_image) break;
        vTaskDelay(1);
    }
    if (!have_image) {
        portENTER_CRITICAL(&s_lock);
        if (s_image_state == COPYING) s_image_state = CANCELLED;
        else s_image_state = FREE;
        portEXIT_CRITICAL(&s_lock);
        send_packet(INSPECT_RESPONSE, INSPECT_IMAGE, INSPECT_TIMEOUT, request_id, NULL, 0);
        return;
    }
    const monitor_camera_frame_t frame = s_image_metadata;
    char boot[33];
    hex_boot(boot, frame.boot_id);
    const int length = snprintf((char *)s_tx_packet.payload, sizeof(s_tx_packet.payload),
        "{\"boot_id\":\"%s\",\"sequence\":%" PRIu64 ",\"source_us\":%" PRId64 ","
        "\"delivered_us\":%" PRId64 ",\"transfer_started_us\":%" PRId64 ","
        "\"width\":320,\"height\":240,\"format\":\"rgb565-msb\",\"bytes\":%u,"
        "\"coordinates\":\"native-sensor\"}", boot, frame.sequence, frame.capture_started_us,
        frame.delivered_us, esp_timer_get_time(), (unsigned)MONITOR_CAMERA_FRAME_BYTES);
    bool ok = length > 0 && (size_t)length < sizeof(s_tx_packet.payload) &&
              esp_timer_get_time() - frame.capture_started_us <= MONITOR_CAMERA_MAX_AGE_US &&
              send_packet(INSPECT_RESPONSE, INSPECT_IMAGE, INSPECT_OK, request_id,
                          s_tx_packet.payload, (size_t)length);
    const int64_t transfer_deadline = esp_timer_get_time() + INT64_C(8000000);
    for (size_t offset = 0; ok && offset < frame.length; ) {
        if (esp_timer_get_time() >= transfer_deadline) { ok = false; break; }
        const size_t bytes = frame.length - offset < 1024 ? frame.length - offset : 1024;
        for (size_t i = 0; i < 4; ++i) s_tx_packet.payload[i] = (uint8_t)(offset >> (8 * i));
        memcpy(s_tx_packet.payload + 4, s_image + offset, bytes);
        ok = send_packet(INSPECT_DATA, INSPECT_IMAGE, INSPECT_OK, request_id,
                          s_tx_packet.payload, bytes + 4);
        offset += bytes;
    }
    if (ok) {
        const uint32_t crc = inspect_crc32(s_image, frame.length);
        uint8_t checksum[4];
        for (size_t i = 0; i < 4; ++i) checksum[i] = (uint8_t)(crc >> (8 * i));
        send_packet(INSPECT_END, INSPECT_IMAGE, INSPECT_OK, request_id, checksum, sizeof(checksum));
    }
    portENTER_CRITICAL(&s_lock);
    s_image_state = FREE;
    portEXIT_CRITICAL(&s_lock);
}

static void handle_request(void)
{
    if (s_rx_packet.type != INSPECT_REQUEST || s_rx_packet.request_id == 0 ||
        s_rx_packet.status != 0) {
        send_packet(INSPECT_RESPONSE, s_rx_packet.operation, INSPECT_BAD_REQUEST,
                    s_rx_packet.request_id, NULL, 0);
    } else if (s_rx_packet.operation == INSPECT_INFO && s_rx_packet.length == 0) {
        inspect_info(s_rx_packet.request_id);
    } else if (s_rx_packet.operation == INSPECT_IMAGE && s_rx_packet.length == 0) {
        inspect_image(s_rx_packet.request_id);
    } else if (s_rx_packet.operation == INSPECT_RECONNECT && s_rx_packet.length == 0) {
        monitor_wifi_request_reconnect();
        send_packet(INSPECT_RESPONSE, INSPECT_RECONNECT, INSPECT_OK, s_rx_packet.request_id, NULL, 0);
    } else if ((s_rx_packet.operation == INSPECT_SETTINGS || s_rx_packet.operation == INSPECT_IDENTITY) && s_rx_packet.length == 0) {
        const bool ready = s_rx_packet.operation != INSPECT_IDENTITY || monitor_settings_bootstrap() == ESP_OK;
        const size_t length = monitor_settings_status((char *)s_tx_packet.payload, sizeof(s_tx_packet.payload));
        send_packet(INSPECT_RESPONSE, s_rx_packet.operation, ready && length != 0 ? INSPECT_OK : INSPECT_NOT_READY,
                    s_rx_packet.request_id, s_tx_packet.payload, length);
    } else if (s_rx_packet.operation == INSPECT_SETTINGS_BEGIN || s_rx_packet.operation == INSPECT_SETTINGS_CHUNK) {
        const bool ok = s_rx_packet.operation == INSPECT_SETTINGS_BEGIN ?
            settings_transfer_begin(s_upload, s_rx_packet.payload, s_rx_packet.length, esp_timer_get_time()) :
            settings_transfer_chunk(s_upload, s_rx_packet.payload, s_rx_packet.length, esp_timer_get_time());
        send_packet(INSPECT_RESPONSE, s_rx_packet.operation, ok ? INSPECT_OK : INSPECT_BAD_REQUEST,
                    s_rx_packet.request_id, NULL, 0);
    } else if (s_rx_packet.operation == INSPECT_SETTINGS_COMMIT && s_rx_packet.length == 0 &&
               settings_transfer_finish(s_upload, esp_timer_get_time())) {
        const size_t length = monitor_settings_save(s_upload->kind, s_upload->bytes, s_upload->used,
                                                    (char *)s_tx_packet.payload, sizeof(s_tx_packet.payload));
        settings_transfer_clear(s_upload);
        send_packet(INSPECT_RESPONSE, s_rx_packet.operation, length != 0 ? INSPECT_OK : INSPECT_NOT_READY,
                    s_rx_packet.request_id, s_tx_packet.payload, length);
    } else {
        send_packet(INSPECT_RESPONSE, s_rx_packet.operation, INSPECT_BAD_REQUEST,
                    s_rx_packet.request_id, NULL, 0);
    }
    memset(s_rx_packet.payload, 0, sizeof(s_rx_packet.payload));
}

static void usb_task(void *argument)
{
    (void)argument;
    size_t used = 0;
    bool discard = false;
    int64_t last_byte_us = 0;
    for (;;) {
        uint8_t incoming[64];
        const int received = usb_serial_jtag_read_bytes(incoming, sizeof(incoming), pdMS_TO_TICKS(20));
        const int64_t now = esp_timer_get_time();
        settings_transfer_expire(s_upload, now);
        if (used != 0 && now - last_byte_us > INT64_C(1000000)) {
            used = 0;
            discard = true;
        }
        for (int i = 0; i < received; ++i) {
            last_byte_us = now;
            if (incoming[i] == 0) {
                if (!discard && inspect_decode(s_rx_wire, used, &s_rx_packet)) handle_request();
                used = 0;
                discard = false;
            } else if (!discard) {
                if (used == sizeof(s_rx_wire)) { used = 0; discard = true; }
                else s_rx_wire[used++] = incoming[i];
            }
        }
        memset(incoming, 0, sizeof(incoming));
        if (used == 0) memset(s_rx_wire, 0, sizeof(s_rx_wire));
        diagnostic_t diagnostic;
        if (xQueueReceive(s_diagnostics, &diagnostic, 0) == pdTRUE) {
            send_packet(INSPECT_LOG, 0, INSPECT_OK, 0, diagnostic.text, diagnostic.length);
        }
    }
}

esp_err_t monitor_inspect_init(void)
{
    if (s_initialized) return ESP_ERR_INVALID_STATE;
    s_image = heap_caps_malloc(MONITOR_CAMERA_FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_upload = heap_caps_calloc(1, sizeof(*s_upload), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_diagnostics = xQueueCreate(4, sizeof(diagnostic_t));
    if (s_image == NULL || s_upload == NULL || s_diagnostics == NULL) {
        heap_caps_free(s_image);
        heap_caps_free(s_upload);
        if (s_diagnostics != NULL) vQueueDelete(s_diagnostics);
        return ESP_ERR_NO_MEM;
    }
    usb_serial_jtag_driver_config_t config = { .tx_buffer_size = 1024, .rx_buffer_size = 1024 };
    const esp_err_t error = usb_serial_jtag_driver_install(&config);
    if (error != ESP_OK) {
        heap_caps_free(s_image);
        heap_caps_free(s_upload);
        vQueueDelete(s_diagnostics);
        return error;
    }
    esp_chip_info(&s_chip);
    esp_flash_get_size(NULL, &s_flash_bytes);
    monitor_camera_get_status(&s_capture);
    s_settings_error = monitor_camera_get_settings(&s_settings);
    if (xTaskCreate(usb_task, "inspection", 16384, NULL, 1, NULL) != pdPASS) {
        usb_serial_jtag_driver_uninstall();
        heap_caps_free(s_image);
        heap_caps_free(s_upload);
        vQueueDelete(s_diagnostics);
        return ESP_ERR_NO_MEM;
    }
    esp_log_set_vprintf(diagnostic_printf);
    s_initialized = true;
    return ESP_OK;
}

void monitor_inspect_publish(const monitor_camera_frame_t *frame)
{
    if (!s_initialized) return;
    monitor_camera_status_t capture;
    monitor_camera_settings_t settings;
    monitor_camera_get_status(&capture);
    const esp_err_t settings_error = monitor_camera_get_settings(&settings);
    portENTER_CRITICAL(&s_lock);
    s_capture = capture;
    s_settings = settings;
    s_settings_error = settings_error;
    const bool copy = frame != NULL && frame->data != NULL &&
                      frame->length == MONITOR_CAMERA_FRAME_BYTES &&
                      frame->width == MONITOR_CAMERA_WIDTH && frame->height == MONITOR_CAMERA_HEIGHT &&
                      frame->format == MONITOR_CAMERA_RGB565 && s_image_state == REQUESTED;
    if (copy) s_image_state = COPYING;
    portEXIT_CRITICAL(&s_lock);
    if (!copy) return;
    /* Single fixed copy; no camera pointer is published to the USB task. */
    memcpy(s_image, frame->data, frame->length);
    portENTER_CRITICAL(&s_lock);
    if (s_image_state == COPYING) {
        s_image_metadata = *frame;
        s_image_metadata.data = NULL;
        s_image_state = READY;
    } else if (s_image_state == CANCELLED) {
        s_image_state = FREE;
    }
    portEXIT_CRITICAL(&s_lock);
}
