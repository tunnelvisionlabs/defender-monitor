#include "monitor_ota.h"
#include "ota_boot_port.h"
#include <string.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#if MONITOR_OTA_TEST_FAULT == 2
#include "freertos/task.h"
#endif

#define HEALTH_DEADLINE_US INT64_C(30000000)
#define HEALTH_WINDOW_US INT64_C(2000000)
#define PROGRESS_AGE_US INT64_C(1000000)

static portMUX_TYPE s_boot_lock = portMUX_INITIALIZER_UNLOCKED;
static ota_boot_status_t s_boot = {.state = "starting", .reason = "not_initialized"};
static bool s_started, s_pending, s_finished, s_inspection_ready;
static int64_t s_started_us, s_window_us, s_worker_us, s_network_us, s_inspection_us;
static uint64_t s_first_capture, s_first_display;

void ota_boot_snapshot(ota_boot_status_t *status)
{
    portENTER_CRITICAL(&s_boot_lock); *status = s_boot; portEXIT_CRITICAL(&s_boot_lock);
}
bool ota_boot_ready(void)
{
    ota_boot_status_t status; ota_boot_snapshot(&status); return status.healthy;
}
void monitor_ota_worker_progress(void)
{
    portENTER_CRITICAL(&s_boot_lock); s_worker_us = esp_timer_get_time(); portEXIT_CRITICAL(&s_boot_lock);
}
void monitor_ota_network_progress(void)
{
    portENTER_CRITICAL(&s_boot_lock); s_network_us = esp_timer_get_time(); portEXIT_CRITICAL(&s_boot_lock);
}
void monitor_ota_inspection_progress(bool ready)
{
    portENTER_CRITICAL(&s_boot_lock);
    s_inspection_us = esp_timer_get_time(); s_inspection_ready = ready;
    portEXIT_CRITICAL(&s_boot_lock);
}
static void result(const char *state, const char *reason, bool healthy)
{
    portENTER_CRITICAL(&s_boot_lock);
    s_boot.state = state; s_boot.reason = reason; s_boot.healthy = healthy;
    portEXIT_CRITICAL(&s_boot_lock);
}
void monitor_ota_boot_begin(void)
{
    if (s_started) return;
    s_started = true; s_started_us = esp_timer_get_time();
    ota_boot_facts_t facts = {0};
    if (ota_boot_port_facts(&facts) != ESP_OK || (!facts.pending && !facts.confirmed)) {
        result("failed", "boot_metadata", false); s_finished = true;
        /* Do not disarm the bootloader watchdog when the running image cannot
         * prove it is the selected, confirmed image or its pending candidate. */
        ota_boot_port_reject(); return;
    }
    s_pending = facts.pending;
    portENTER_CRITICAL(&s_boot_lock); memcpy(s_boot.failed_elf, facts.failed_elf, sizeof(facts.failed_elf)); portEXIT_CRITICAL(&s_boot_lock);
    result(s_pending ? "pending_confirmation" : "starting", "local_health", false);
#if MONITOR_OTA_TEST_FAULT == 2
    /* Deliberately block before hardware/storage initialization. Only the
     * retained bootloader watchdog can recover this pending trial image. */
    if (s_pending) for (;;) vTaskDelay(pdMS_TO_TICKS(100));
#elif MONITOR_OTA_TEST_FAULT == 3
    if (s_pending) ota_boot_port_reject();
#endif
}
void monitor_ota_health_step(bool services_ready)
{
    if (!s_started || s_finished) return;
    const int64_t now = esp_timer_get_time();
    if (now - s_started_us >= HEALTH_DEADLINE_US) {
        result("failed", "health_deadline", false); s_finished = true;
        if (s_pending) ota_boot_port_reject();
        else ota_boot_port_release_watchdog(); /* Confirmed baseline stays inspectable. */
        return;
    }
    ota_health_sample_t sample = {0}; ota_boot_port_sample(&sample);
#if MONITOR_OTA_TEST_FAULT == 1
    if (s_pending) sample.ready = false;
#endif
    portENTER_CRITICAL(&s_boot_lock);
    const int64_t worker = s_worker_us, network = s_network_us, inspection = s_inspection_us;
    const bool inspection_ready = s_inspection_ready;
    portEXIT_CRITICAL(&s_boot_lock);
    const bool fresh = services_ready && sample.ready && sample.capture > 0 && sample.display > 0 &&
        sample.capture_us > 0 && sample.capture_us <= now && now - sample.capture_us <= PROGRESS_AGE_US &&
        sample.display_us > 0 && sample.display_us <= now && now - sample.display_us <= PROGRESS_AGE_US &&
        worker > 0 && worker <= now && now - worker <= PROGRESS_AGE_US &&
        network > 0 && network <= now && now - network <= PROGRESS_AGE_US &&
        inspection_ready && inspection > 0 && inspection <= now && now - inspection <= PROGRESS_AGE_US;
    if (!fresh) { s_window_us = 0; return; }
    if (s_window_us == 0) {
        s_window_us = now; s_first_capture = sample.capture; s_first_display = sample.display; return;
    }
    if (now - s_window_us < HEALTH_WINDOW_US || sample.capture <= s_first_capture || sample.display <= s_first_display) return;
    if (s_pending && ota_boot_port_confirm() != ESP_OK) {
        result("failed", "confirmation_write", false); s_finished = true; ota_boot_port_reject(); return;
    }
    const char *reason = "local_health_passed";
#if MONITOR_OTA_TEST_FAULT == 4
    reason = "local_health_trial_passed";
#endif
    result(s_boot.failed_elf[0] && !s_pending ? "rolled_back" : "confirmed", reason, true);
    s_finished = true;
    /* No feed during startup: a hung initializer, owner loop, or confirmation
     * write cannot keep a pending candidate alive indefinitely. */
    ota_boot_port_release_watchdog();
}
