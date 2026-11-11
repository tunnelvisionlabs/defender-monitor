#include "ota_boot_port.h"
#include "monitor_camera.h"
#include "monitor_preview.h"
#include "monitor_settings.h"
#include "monitor_calibration.h"
#include <stdio.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "hal/wdt_hal.h"
#include "sdkconfig.h"

#if !CONFIG_BOOTLOADER_WDT_ENABLE || !CONFIG_BOOTLOADER_WDT_DISABLE_IN_USER_CODE || CONFIG_BOOTLOADER_WDT_TIME_MS != 60000
#error "Refresh sdkconfig: startup health requires the retained 60-second RTC watchdog."
#endif

static bool s_candidate;

esp_err_t ota_boot_port_facts(ota_boot_facts_t *facts)
{
    memset(facts, 0, sizeof(*facts));
    const esp_partition_t *running = esp_ota_get_running_partition(), *boot = esp_ota_get_boot_partition();
    esp_ota_img_states_t state;
    if (running == NULL || boot == NULL || running->address != boot->address ||
        esp_ota_get_state_partition(running, &state) != ESP_OK) return ESP_ERR_INVALID_STATE;
    facts->pending = state == ESP_OTA_IMG_PENDING_VERIFY;
    s_candidate = facts->pending;
    facts->confirmed = state == ESP_OTA_IMG_VALID;
    if (facts->pending && !esp_ota_check_rollback_is_possible()) return ESP_ERR_INVALID_STATE;
    /* Capture this before another transfer can replace the rejected image. SDK
     * metadata is the durable outcome; no second settings/journal format. */
    const esp_partition_t *invalid = esp_ota_get_last_invalid_partition();
    esp_app_desc_t desc;
    if (!facts->pending && invalid != NULL && invalid->address != running->address &&
        esp_ota_get_partition_description(invalid, &desc) == ESP_OK)
        for (size_t i = 0; i < 32; ++i) snprintf(facts->failed_elf + 2 * i, 3, "%02x", desc.app_elf_sha256[i]);
    return ESP_OK;
}
void ota_boot_port_sample(ota_health_sample_t *sample)
{
    monitor_camera_status_t camera; monitor_camera_get_status(&camera);
    monitor_preview_status_t preview = {0}; monitor_preview_get_status(&preview);
    sample->ready = camera.ready && camera.controls_valid && camera.settling_frames == 0 &&
        preview.display_ready && preview.state == MONITOR_PREVIEW_LIVE && preview.display_error == ESP_OK &&
        monitor_settings_boot_ready() && monitor_calibration_boot_ready();
    sample->capture = camera.frames_delivered; sample->display = preview.rendered;
    sample->capture_us = camera.last_capture_started_us; sample->display_us = preview.last_rendered_capture_us;
}
esp_err_t ota_boot_port_confirm(void) { return esp_ota_mark_app_valid_cancel_rollback(); }
void ota_boot_port_release_watchdog(void)
{
    wdt_hal_context_t watchdog = RWDT_HAL_CONTEXT_DEFAULT();
    wdt_hal_write_protect_disable(&watchdog); wdt_hal_disable(&watchdog); wdt_hal_write_protect_enable(&watchdog);
}
void ota_boot_port_reject(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition(), *boot = esp_ota_get_boot_partition();
    esp_ota_img_states_t state;
    if (s_candidate && running != NULL && boot != NULL && running->address == boot->address &&
        esp_ota_get_state_partition(running, &state) == ESP_OK &&
        (state == ESP_OTA_IMG_PENDING_VERIFY || state == ESP_OTA_IMG_VALID))
        (void)esp_ota_mark_app_invalid_rollback_and_reboot();
    /* A confirmation write can report failure after changing flash. The boot
     * was originally pending: reject it even if readback now says VALID. */
    /* If invalidation fails, resetting a still-pending application lets the
     * bootloader abort it. Never confirm to escape a metadata/storage error. */
    esp_restart();
}
