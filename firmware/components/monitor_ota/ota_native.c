#include "ota_port.h"
#include "ota_selection.h"
#include "monitor_build.h"
#include "monitor_camera.h"
#include "monitor_settings.h"
#include "monitor_wifi.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include "esp_flash.h"
#include "esp_flash_partitions.h"
#include "bootloader_common.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/sha256.h"
#include "sdkconfig.h"

#if CONFIG_ESP_TLS_INSECURE || !CONFIG_MBEDTLS_HAVE_TIME_DATE
#error "OTA requires TLS peer verification and certificate date checks; refresh sdkconfig.defaults."
#endif

static TaskHandle_t s_worker;
static esp_http_client_handle_t s_http;
static esp_ota_handle_t s_writer;
static bool s_writing;
static const esp_partition_t *s_target;
static bool s_media_type;

static esp_err_t response_event(esp_http_client_event_t *event)
{
    if (event->event_id == HTTP_EVENT_ON_HEADER && event->header_key != NULL &&
        strcasecmp(event->header_key, "Content-Type") == 0)
        s_media_type = event->header_value != NULL && strcmp(event->header_value, "application/octet-stream") == 0;
    return ESP_OK;
}

void ota_port_identity(char logical[33], char boot[33], char elf[65])
{
    monitor_settings_get_identity(logical);
    monitor_build_elf_sha256(elf);
    monitor_camera_status_t camera;
    monitor_camera_get_status(&camera);
    for (size_t i = 0; i < sizeof(camera.boot_id); ++i) snprintf(boot + 2 * i, 3, "%02x", camera.boot_id[i]);
}
static esp_err_t flash_digest(uint32_t address, size_t length, char output[65])
{
    uint8_t bytes[256], digest[32];
    mbedtls_sha256_context hash;
    mbedtls_sha256_init(&hash);
    esp_err_t error = mbedtls_sha256_starts(&hash, 0) == 0 ? ESP_OK : ESP_FAIL;
    for (size_t offset = 0; offset < length && error == ESP_OK; ) {
        size_t count = length - offset;
        if (count > sizeof(bytes)) count = sizeof(bytes);
        error = esp_flash_read(NULL, bytes, address + offset, count);
        if (error == ESP_OK && mbedtls_sha256_update(&hash, bytes, count) != 0) error = ESP_FAIL;
        offset += count;
    }
    if (mbedtls_sha256_finish(&hash, digest) != 0) error = ESP_FAIL;
    mbedtls_sha256_free(&hash);
    output[0] = 0;
    if (error == ESP_OK) for (size_t i = 0; i < sizeof(digest); ++i) snprintf(output + 2 * i, 3, "%02x", digest[i]);
    return error;
}
esp_err_t ota_port_facts(uint32_t bootloader_size, ota_facts_t *facts)
{
    memset(facts, 0, sizeof(*facts));
    if (!CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE || bootloader_size < 24 ||
        bootloader_size > CONFIG_PARTITION_TABLE_OFFSET) return ESP_ERR_NOT_SUPPORTED;
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *target = esp_ota_get_next_update_partition(NULL);
    const esp_partition_t *metadata = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, NULL);
    uint8_t before[32], after[32];
    if (running == NULL || target == NULL || metadata == NULL || metadata->size != 8192 ||
        running->type != ESP_PARTITION_TYPE_APP || target->type != ESP_PARTITION_TYPE_APP ||
        running->address == target->address || running->size != OTA_MAX_IMAGE || target->size != OTA_MAX_IMAGE ||
        (running->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0 && running->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_1) ||
        (target->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0 && target->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_1) ||
        esp_partition_get_sha256(metadata, before) != ESP_OK) return ESP_ERR_INVALID_STATE;
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    esp_ota_select_entry_t entries[2];
    if (esp_partition_read(metadata, 0, &entries[0], sizeof(entries[0])) != ESP_OK ||
        esp_partition_read(metadata, metadata->erase_size, &entries[1], sizeof(entries[1])) != ESP_OK)
        return ESP_FAIL;
    const int active = bootloader_common_get_active_otadata(entries);
    esp_ota_img_states_t state;
    esp_err_t state_error = esp_ota_get_state_partition(running, &state);
    bool safe = state_error == ESP_OK && (state == ESP_OTA_IMG_VALID || state == ESP_OTA_IMG_UNDEFINED);
    if (state_error == ESP_ERR_NOT_FOUND && running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0) {
        uint8_t bytes[256]; safe = true;
        for (size_t offset = 0; safe && offset < metadata->size; offset += sizeof(bytes)) {
            if (esp_partition_read(metadata, offset, bytes, sizeof(bytes)) != ESP_OK) return ESP_FAIL;
            for (size_t i = 0; i < sizeof(bytes); ++i) if (bytes[i] != 0xff) safe = false;
        }
    }
    if (esp_partition_get_sha256(metadata, after) != ESP_OK || memcmp(before, after, 32) != 0) return ESP_ERR_INVALID_STATE;
    facts->safe = safe && boot != NULL && boot->address == running->address;
    facts->running = running->address; facts->target = target->address; facts->target_size = target->size;
    /* esp_ota_begin erases the inactive metadata sector before reusing its app.
     * Bind the active SDK record; whole-partition hashes above only establish a
     * coherent snapshot. The selected/running slot and native state stay checked. */
    if (!ota_selection_fingerprint(entries, active, facts->selection_sha256)) return ESP_ERR_INVALID_STATE;
    esp_err_t error = flash_digest(CONFIG_PARTITION_TABLE_OFFSET, ESP_PARTITION_TABLE_MAX_LEN, facts->table_sha256);
    return error == ESP_OK ? flash_digest(0, bootloader_size, facts->bootloader_sha256) : error;
}
static void worker(void *argument)
{
    (void)argument;
    for (;;) { ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(200)); monitor_ota_step(); }
}
esp_err_t ota_port_start(void)
{
    /* SDK diagnostics must not echo a private source route or bearer header. */
    esp_log_level_set("HTTP_CLIENT", ESP_LOG_NONE);
    esp_log_level_set("esp-tls", ESP_LOG_NONE);
    esp_log_level_set("esp-tls-mbedtls", ESP_LOG_NONE);
    esp_log_level_set("transport_base", ESP_LOG_NONE);
    return xTaskCreate(worker, "ota_stage", 6144, NULL, 1, &s_worker) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
void ota_port_wake(void) { xTaskNotifyGive(s_worker); }
bool ota_port_online(void)
{
    monitor_wifi_status_t wifi; monitor_wifi_get_status(&wifi);
    return wifi.state == MONITOR_WIFI_CONNECTED;
}
unsigned ota_port_stack_free(void)
{
    return s_worker == NULL ? 0 : (unsigned)uxTaskGetStackHighWaterMark(s_worker);
}
esp_err_t ota_port_open(const char *url, const char *certificate, const char *server_name,
                         const char *token, int64_t utc_s, size_t size)
{
    /* UTC comes through the existing authenticated owner channel. TLS retains
     * normal certificate validity checks; capture age uses monotonic time. */
    const struct timeval utc = {.tv_sec = (time_t)utc_s, .tv_usec = 0};
    if (settimeofday(&utc, NULL) != 0) return ESP_FAIL;
    const esp_http_client_config_t config = {
        .url = url, .cert_pem = certificate, .common_name = server_name,
        .skip_cert_common_name_check = false, .disable_auto_redirect = true,
        .timeout_ms = 4000, .buffer_size = 1024, .buffer_size_tx = 512,
        .transport_type = HTTP_TRANSPORT_OVER_SSL, .keep_alive_enable = false,
        .event_handler = response_event,
    };
    s_media_type = false;
    s_http = esp_http_client_init(&config);
    if (s_http == NULL) return ESP_ERR_NO_MEM;
    char authorization[72]; snprintf(authorization, sizeof(authorization), "Bearer %s", token);
    esp_err_t error = esp_http_client_set_header(s_http, "Authorization", authorization);
    memset(authorization, 0, sizeof(authorization));
    if (error == ESP_OK) error = esp_http_client_open(s_http, 0);
    if (error != ESP_OK) {
        int tls_code = 0, tls_flags = 0;
        const esp_err_t tls_error = esp_http_client_get_and_clear_last_tls_error(s_http, &tls_code, &tls_flags);
        /* SDK text can include the private source route. Numeric diagnostics
         * distinguish connection, allocation, and verification failures safely. */
        ESP_LOGW("monitor_ota", "source_open sdk=%d socket=%d tls=%d code=%d flags=%d",
                 (int)error, esp_http_client_get_errno(s_http), (int)tls_error, tls_code, tls_flags);
        return error;
    }
    int64_t length = esp_http_client_fetch_headers(s_http);
    const bool chunked = esp_http_client_is_chunked_response(s_http);
    const int status = esp_http_client_get_status_code(s_http);
    const bool valid = length == (int64_t)size && !chunked && status == 200 && s_media_type;
    if (!valid) ESP_LOGW("monitor_ota", "source_headers length=%lld expected=%u status=%d media=%d chunked=%d",
                         (long long)length, (unsigned)size, status, s_media_type, chunked);
    return valid ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}
int ota_port_read(uint8_t *output, size_t capacity, unsigned timeout_ms)
{
    if (s_http == NULL || capacity > OTA_CHUNK) return -1;
    esp_http_client_set_timeout_ms(s_http, (int)timeout_ms);
    int count = esp_http_client_read(s_http, (char *)output, (int)capacity);
    if (count == -ESP_ERR_HTTP_EAGAIN) return OTA_READ_AGAIN;
    const bool complete = esp_http_client_is_complete_data_received(s_http);
    if (count < 0 || (count == 0 && !complete)) {
        int tls_code = 0, tls_flags = 0;
        const esp_err_t tls_error = esp_http_client_get_and_clear_last_tls_error(s_http, &tls_code, &tls_flags);
        ESP_LOGW("monitor_ota", "source_read bytes=%d complete=%d socket=%d tls=%d code=%d flags=%d",
                 count, complete, esp_http_client_get_errno(s_http), (int)tls_error, tls_code, tls_flags);
    }
    if (count == 0 && !complete) return -1;
    return count;
}
void ota_port_close(void)
{
    if (s_http != NULL) { esp_http_client_close(s_http); esp_http_client_cleanup(s_http); s_http = NULL; }
}
esp_err_t ota_port_begin(uint32_t address)
{
    s_target = esp_ota_get_next_update_partition(NULL);
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    if (s_target == NULL || running == NULL || boot == NULL || s_target->address != address ||
        address == running->address || boot->address != running->address) return ESP_ERR_INVALID_STATE;
    esp_err_t error = esp_ota_begin(s_target, OTA_WITH_SEQUENTIAL_WRITES, &s_writer);
    s_writing = error == ESP_OK; return error;
}
esp_err_t ota_port_write(const uint8_t *bytes, size_t length)
{
    return s_writing ? esp_ota_write(s_writer, bytes, length) : ESP_ERR_INVALID_STATE;
}
esp_err_t ota_port_finish(void)
{
    if (!s_writing) return ESP_ERR_INVALID_STATE;
    s_writing = false; return esp_ota_end(s_writer);
}
void ota_port_abort(void)
{
    if (s_writing) { esp_ota_abort(s_writer); s_writing = false; }
}
esp_err_t ota_port_readback(uint32_t address, size_t offset, uint8_t *bytes, size_t length)
{
    if (s_target == NULL || s_target->address != address || offset > s_target->size || length > s_target->size - offset)
        return ESP_ERR_INVALID_ARG;
    return esp_partition_read(s_target, offset, bytes, length);
}
void ota_port_yield(void) { vTaskDelay(1); }
esp_err_t ota_port_select(uint32_t address)
{
    const esp_partition_t *running = esp_ota_get_running_partition(), *next = esp_ota_get_next_update_partition(NULL);
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    esp_ota_img_states_t state;
    if (running == NULL || next == NULL || next->address != address || running->address == address ||
        boot == NULL || boot->address != running->address || esp_ota_get_state_partition(running, &state) != ESP_OK ||
        state != ESP_OTA_IMG_VALID) return ESP_ERR_INVALID_STATE;
    return esp_ota_set_boot_partition(next);
}
void ota_port_restart(void) { vTaskDelay(pdMS_TO_TICKS(1000)); esp_restart(); }
