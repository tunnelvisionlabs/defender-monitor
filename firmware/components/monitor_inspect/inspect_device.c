#include "inspect_service.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_ota_ops.h"
#include "esp_psram.h"
#include "esp_timer.h"
#include "monitor_build.h"
#include "monitor_preview.h"
#include "monitor_wifi.h"
#include "monitor_settings.h"
#include "monitor_calibration.h"
#include "inspect_https.h"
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

size_t inspect_device_info(char *output, size_t capacity)
{
    uint32_t s_flash_bytes = 0;
    esp_chip_info_t s_chip;
    esp_chip_info(&s_chip);
    esp_flash_get_size(NULL, &s_flash_bytes);
    monitor_camera_status_t capture;
    monitor_camera_settings_t settings;
    esp_err_t settings_error;
    inspect_service_status(&capture, &settings, &settings_error);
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
    inspect_hex_boot(boot, capture.boot_id);
    const int64_t now = esp_timer_get_time();
    const int64_t age = capture.frames_delivered == 0 ? -1 : now - capture.last_capture_started_us;
    char network[512];
    if (monitor_wifi_status_json(network, sizeof(network)) == 0) strcpy(network, "null");
    char https[384], identity[33];
    if (inspect_https_status(https, sizeof(https)) == 0) strcpy(https, "null");
    monitor_settings_get_identity(identity);
    char calibration[320];
    if (monitor_calibration_summary(calibration, sizeof(calibration)) == 0) strcpy(calibration, "null");
    const int length = snprintf(output, capacity,
        "{\"protocol\":1,\"project\":\"%s\",\"version\":\"%s\",\"idf\":\"%s\","
        "\"elf_sha256\":\"%s\",\"contract\":%s,\"boot_id\":\"%s\",\"uptime_us\":%" PRId64 ","
        "\"chip\":{\"model\":%d,\"revision\":%u,\"flash_bytes\":%" PRIu32 ",\"psram_bytes\":%u},"
        "\"running_partition\":{\"label\":\"%s\",\"offset\":%" PRIu32 ",\"size\":%" PRIu32 "},"
        "\"boot_selection\":{\"stable\":%s,\"offset\":%" PRIu32 ",\"ota_state\":\"%s\",\"otadata_sha256\":\"%s\"},"
        "\"capture\":{\"ready\":%s,\"sensor_pid\":%u,\"frames\":%" PRIu64 ",\"failures\":%" PRIu64 ","
        "\"source_us\":%" PRId64 ",\"source_age_us\":%" PRId64 ",\"error\":%d,"
        "\"controls_valid\":%s,\"controls_revision\":%u,\"settling_frames\":%u},"
        "\"camera_settings\":{\"valid\":%s,\"source\":\"driver_control_state\","
        "\"format\":\"rgb565-msb\",\"width\":320,\"height\":240,\"xclk_hz\":20000000,"
        "\"hmirror\":%d,\"vflip\":%d,\"brightness\":%d,\"contrast\":%d,\"saturation\":%d,"
        "\"auto_exposure\":%d,\"auto_gain\":%d,\"auto_white_balance\":%d,"
        "\"exposure_control_value\":%d,\"gain_control_value\":%d},"
        "\"preview\":{\"ready\":%s,\"rendered\":%" PRIu64 ",\"state\":%d,\"pending\":%s},"
        "\"calibration\":%s,\"network\":%s,\"https\":%s,\"logical_id\":\"%s\","
        "\"ota\":{\"protocol\":1,\"staging\":true,\"activation\":true,\"upload\":true},"
        "\"recognition\":{\"protocol\":1},"
        "\"free_internal\":%u,\"free_psram\":%u}",
        app->project_name, app->version, app->idf_ver, elf, monitor_build_contract(), boot, now,
        (int)s_chip.model, (unsigned)s_chip.revision, s_flash_bytes, (unsigned)esp_psram_get_size(),
        running == NULL ? "unknown" : running->label, running == NULL ? 0 : running->address,
        running == NULL ? 0 : running->size,
        boot_stable ? "true" : "false", boot_partition == NULL ? 0 : boot_partition->address,
        ota_state, otadata_hash,
        capture.ready ? "true" : "false", capture.sensor_pid, capture.frames_delivered,
        capture.acquisition_failures, capture.last_capture_started_us, age, (int)capture.last_error,
        capture.controls_valid ? "true" : "false", (unsigned)capture.controls_revision, capture.settling_frames,
        settings_error == ESP_OK ? "true" : "false", settings.hmirror, settings.vflip,
        settings.brightness, settings.contrast, settings.saturation, settings.auto_exposure,
        settings.auto_gain, settings.auto_white_balance, settings.exposure_control_value,
        settings.gain_control_value, preview.display_ready ? "true" : "false", preview.rendered,
        (int)preview.state, preview.transfer_pending ? "true" : "false",
        calibration, network, https, identity,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    return length > 0 && (size_t)length < capacity ? (size_t)length : 0;
}
