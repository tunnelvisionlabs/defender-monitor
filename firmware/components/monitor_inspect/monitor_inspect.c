#include "monitor_inspect.h"
#include "monitor_ota.h"
#include "inspect_protocol.h"
#include "settings_transfer.h"
#include "inspect_service.h"
#include "inspect_https.h"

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

typedef struct { uint16_t length; char text[254]; } diagnostic_t;
typedef struct {
    inspect_packet_t rx_packet, tx_packet;
    uint8_t rx_wire[INSPECT_WIRE_MAX], tx_wire[INSPECT_WIRE_MAX + 1];
} usb_workspace_t;
static bool s_initialized;
static QueueHandle_t s_diagnostics;
/* The USB driver copies through its internal rings. Keep CPU-only packet and
 * wire storage in PSRAM, leaving internal memory for DMA and task stacks. */
static usb_workspace_t *s_usb;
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
    s_usb->tx_packet.type = type;
    s_usb->tx_packet.operation = operation;
    s_usb->tx_packet.status = status;
    s_usb->tx_packet.request_id = request_id;
    s_usb->tx_packet.length = length;
    if (data != NULL && data != s_usb->tx_packet.payload) memcpy(s_usb->tx_packet.payload, data, length);
    const size_t encoded = inspect_encode(&s_usb->tx_packet, s_usb->tx_wire + 1, sizeof(s_usb->tx_wire) - 1);
    if (encoded == 0) return false;
    /* Discard any unframed ROM/startup output before the first response too. */
    s_usb->tx_wire[0] = 0;
    const size_t bytes = encoded + 1;
    size_t sent = 0;
    const int64_t deadline = esp_timer_get_time() + INT64_C(200000);
    while (sent < bytes && esp_timer_get_time() < deadline) {
        /* SDK writes enqueue the complete supplied span, not a partial span.
         * Keep every enqueue below the ring capacity even for a large frame. */
        const size_t chunk = bytes - sent < 256 ? bytes - sent : 256;
        const int written = usb_serial_jtag_write_bytes(s_usb->tx_wire + sent, chunk,
                                                        pdMS_TO_TICKS(20));
        if (written < 0) return false;
        sent += (size_t)written;
        if (written == 0) vTaskDelay(1);
    }
    return sent == bytes;
}

static bool usb_sink(void *context, uint8_t type, uint8_t operation, uint8_t status,
                      uint32_t id, const void *data, size_t length)
{
    (void)context;
    return send_packet(type, operation, status, id, data, length);
}

static void handle_request(void)
{
    if (s_usb->rx_packet.type != INSPECT_REQUEST || s_usb->rx_packet.request_id == 0 ||
        s_usb->rx_packet.status != 0) {
        send_packet(INSPECT_RESPONSE, s_usb->rx_packet.operation, INSPECT_BAD_REQUEST,
                    s_usb->rx_packet.request_id, NULL, 0);
    } else if (!monitor_ota_mutations_allowed() &&
               s_usb->rx_packet.operation != INSPECT_INFO && s_usb->rx_packet.operation != INSPECT_IMAGE &&
               s_usb->rx_packet.operation != INSPECT_OBSERVATION &&
               s_usb->rx_packet.operation != INSPECT_SETTINGS && s_usb->rx_packet.operation != INSPECT_CAL_STATUS &&
               s_usb->rx_packet.operation != INSPECT_CAL_SAVED) {
        settings_transfer_clear(s_upload);
        send_packet(INSPECT_RESPONSE, s_usb->rx_packet.operation, INSPECT_NOT_READY, s_usb->rx_packet.request_id, NULL, 0);
    } else if ((s_usb->rx_packet.operation == INSPECT_INFO || s_usb->rx_packet.operation == INSPECT_OBSERVATION) &&
               s_usb->rx_packet.length == 0) {
        inspect_service_respond(s_usb->rx_packet.operation, s_usb->rx_packet.request_id,
                               usb_sink, NULL, s_usb->tx_packet.payload);
    } else if (s_usb->rx_packet.operation == INSPECT_IMAGE && s_usb->rx_packet.length == 0) {
        inspect_service_respond(INSPECT_IMAGE, s_usb->rx_packet.request_id, usb_sink, NULL, s_usb->tx_packet.payload);
    } else if (inspect_service_calibration(s_usb->rx_packet.operation, s_usb->rx_packet.request_id,
                 s_usb->rx_packet.payload, s_usb->rx_packet.length, usb_sink, NULL, s_usb->tx_packet.payload, 0)) {
        /* Complete calibration commands use the same owner-task path as HTTPS. */
    } else if (s_usb->rx_packet.operation == INSPECT_RECONNECT && s_usb->rx_packet.length == 0) {
        monitor_wifi_request_reconnect();
        send_packet(INSPECT_RESPONSE, INSPECT_RECONNECT, INSPECT_OK, s_usb->rx_packet.request_id, NULL, 0);
    } else if ((s_usb->rx_packet.operation == INSPECT_SETTINGS || s_usb->rx_packet.operation == INSPECT_IDENTITY) && s_usb->rx_packet.length == 0) {
        const bool ready = s_usb->rx_packet.operation != INSPECT_IDENTITY || monitor_settings_bootstrap() == ESP_OK;
        const size_t length = monitor_settings_status((char *)s_usb->tx_packet.payload, sizeof(s_usb->tx_packet.payload));
        send_packet(INSPECT_RESPONSE, s_usb->rx_packet.operation, ready && length != 0 ? INSPECT_OK : INSPECT_NOT_READY,
                    s_usb->rx_packet.request_id, s_usb->tx_packet.payload, length);
    } else if (s_usb->rx_packet.operation == INSPECT_SETTINGS_BEGIN || s_usb->rx_packet.operation == INSPECT_SETTINGS_CHUNK) {
        const bool ok = s_usb->rx_packet.operation == INSPECT_SETTINGS_BEGIN ?
            settings_transfer_begin(s_upload, s_usb->rx_packet.payload, s_usb->rx_packet.length, esp_timer_get_time()) :
            settings_transfer_chunk(s_upload, s_usb->rx_packet.payload, s_usb->rx_packet.length, esp_timer_get_time());
        send_packet(INSPECT_RESPONSE, s_usb->rx_packet.operation, ok ? INSPECT_OK : INSPECT_BAD_REQUEST,
                    s_usb->rx_packet.request_id, NULL, 0);
    } else if (s_usb->rx_packet.operation == INSPECT_SETTINGS_COMMIT && s_usb->rx_packet.length == 0 &&
               settings_transfer_finish(s_upload, esp_timer_get_time())) {
        const size_t length = monitor_settings_save(s_upload->kind, s_upload->bytes, s_upload->used,
                                                    (char *)s_usb->tx_packet.payload, sizeof(s_usb->tx_packet.payload));
        settings_transfer_clear(s_upload);
        send_packet(INSPECT_RESPONSE, s_usb->rx_packet.operation, length != 0 ? INSPECT_OK : INSPECT_NOT_READY,
                    s_usb->rx_packet.request_id, s_usb->tx_packet.payload, length);
    } else {
        send_packet(INSPECT_RESPONSE, s_usb->rx_packet.operation, INSPECT_BAD_REQUEST,
                    s_usb->rx_packet.request_id, NULL, 0);
    }
    memset(s_usb->rx_packet.payload, 0, sizeof(s_usb->rx_packet.payload));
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
                if (!discard && inspect_decode(s_usb->rx_wire, used, &s_usb->rx_packet)) handle_request();
                used = 0;
                discard = false;
            } else if (!discard) {
                if (used == sizeof(s_usb->rx_wire)) { used = 0; discard = true; }
                else s_usb->rx_wire[used++] = incoming[i];
            }
        }
        memset(incoming, 0, sizeof(incoming));
        if (used == 0) memset(s_usb->rx_wire, 0, sizeof(s_usb->rx_wire));
        diagnostic_t diagnostic;
        if (xQueueReceive(s_diagnostics, &diagnostic, 0) == pdTRUE) {
            send_packet(INSPECT_LOG, 0, INSPECT_OK, 0, diagnostic.text, diagnostic.length);
        }
    }
}

esp_err_t monitor_inspect_init(void)
{
    if (s_initialized) return ESP_ERR_INVALID_STATE;
    const esp_err_t service_error = inspect_service_init();
    if (service_error != ESP_OK) return service_error;
    s_usb = heap_caps_calloc(1, sizeof(*s_usb), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_upload = heap_caps_calloc(1, sizeof(*s_upload), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_diagnostics = xQueueCreate(4, sizeof(diagnostic_t));
    if (s_usb == NULL || s_upload == NULL || s_diagnostics == NULL) {
        heap_caps_free(s_usb); s_usb = NULL;
        heap_caps_free(s_upload);
        if (s_diagnostics != NULL) vQueueDelete(s_diagnostics);
        return ESP_ERR_NO_MEM;
    }
    usb_serial_jtag_driver_config_t config = { .tx_buffer_size = 1024, .rx_buffer_size = 1024 };
    const esp_err_t error = usb_serial_jtag_driver_install(&config);
    if (error != ESP_OK) {
        heap_caps_free(s_usb); s_usb = NULL;
        heap_caps_free(s_upload);
        vQueueDelete(s_diagnostics);
        return error;
    }
    if (xTaskCreate(usb_task, "inspection", 16384, NULL, 1, NULL) != pdPASS) {
        usb_serial_jtag_driver_uninstall();
        heap_caps_free(s_usb); s_usb = NULL;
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
    if (s_initialized) inspect_service_publish(frame);
}

esp_err_t monitor_inspect_network_init(void)
{
    return s_initialized ? inspect_https_init() : ESP_ERR_INVALID_STATE;
}
