#include "monitor_ota.h"
#include "ota_boot_port.h"
#include "freertos/FreeRTOS.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int64_t now = 1000000;
static ota_boot_facts_t facts = {.pending = true};
static ota_health_sample_t sample = {.ready = true};
static unsigned confirmations, rejections, watchdog_releases, locks;
static bool facts_fail, confirm_fail;
int64_t esp_timer_get_time(void) { return now; }
void fake_enter_critical(portMUX_TYPE *lock) { (void)lock; assert(locks++ == 0); }
void fake_exit_critical(portMUX_TYPE *lock) { (void)lock; assert(locks-- == 1); }
esp_err_t ota_boot_port_facts(ota_boot_facts_t *out) { *out = facts; return facts_fail ? ESP_FAIL : ESP_OK; }
void ota_boot_port_sample(ota_health_sample_t *out) { *out = sample; }
esp_err_t ota_boot_port_confirm(void) { ++confirmations; return confirm_fail ? ESP_FAIL : ESP_OK; }
void ota_boot_port_release_watchdog(void) { ++watchdog_releases; }
void ota_boot_port_reject(void) { ++rejections; }
static void fresh(bool advance)
{
    if (advance) { ++sample.capture; ++sample.display; }
    sample.capture_us = sample.display_us = now - 1000;
    monitor_ota_worker_progress(); monitor_ota_network_progress(); monitor_ota_inspection_progress(true);
}
static ota_boot_status_t status(void) { ota_boot_status_t out; ota_boot_snapshot(&out); return out; }

int main(int argc, char **argv)
{
    assert(argc == 2); const char *scenario = argv[1];
    if (strcmp(scenario, "confirmed_initial_boot_does_not_rewrite_selection") == 0 ||
        strcmp(scenario, "confirmed_baseline_health_failure_stays_diagnostic") == 0) {
        facts.pending = false; facts.confirmed = true;
    }
    if (strcmp(scenario, "fallback_reports_rejected_build_after_local_progress") == 0) {
        facts.pending = false; facts.confirmed = true; memset(facts.failed_elf, 'b', 64);
    }
    if (strcmp(scenario, "unreadable_boot_metadata_never_confirms") == 0) facts_fail = true;
    if (strcmp(scenario, "unknown_running_state_never_confirms") == 0) facts.pending = false;
    if (strcmp(scenario, "failed_confirmation_write_rejects_candidate") == 0) confirm_fail = true;
    monitor_ota_boot_begin();
    assert(!ota_boot_ready());
    if (facts_fail || (!facts.pending && !facts.confirmed)) {
        assert(rejections == 1 && watchdog_releases == 0); assert(strcmp(status().state, "failed") == 0); return 0;
    }
    fresh(true); monitor_ota_health_step(true); assert(confirmations == 0 && watchdog_releases == 0);
    now += 2100000;
    if (strcmp(scenario, "stale_interval_requires_new_progress_window") == 0) {
        fresh(true); sample.capture_us = now - 1000001; monitor_ota_health_step(true);
        fresh(true); monitor_ota_health_step(true);
        now += 100000; fresh(true); monitor_ota_health_step(true); assert(confirmations == 0);
        now += 2100000; fresh(true); monitor_ota_health_step(true);
        assert(confirmations == 1 && watchdog_releases == 1 && ota_boot_ready()); return 0;
    }
    const bool valid = strcmp(scenario, "offline_local_progress_confirms_pending_candidate") == 0 ||
        strcmp(scenario, "confirmed_initial_boot_does_not_rewrite_selection") == 0 ||
        strcmp(scenario, "fallback_reports_rejected_build_after_local_progress") == 0 || confirm_fail;
    fresh(true);
    bool services = true;
    if (strstr(scenario, "frozen_capture")) --sample.capture;
    else if (strstr(scenario, "frozen_display")) --sample.display;
    else if (strstr(scenario, "stale_capture")) sample.capture_us = now - 1000001;
    else if (strstr(scenario, "stale_display")) sample.display_us = now - 1000001;
    else if (strstr(scenario, "future_source")) sample.capture_us = now + 1;
    else if (strstr(scenario, "worker_stall")) { now += 1100000; monitor_ota_network_progress(); sample.capture_us = sample.display_us = now - 1000; }
    else if (strstr(scenario, "network_owner_stall")) { now += 1100000; monitor_ota_worker_progress(); sample.capture_us = sample.display_us = now - 1000; }
    else if (strstr(scenario, "inspection_owner_stall")) { now += 1100000; monitor_ota_worker_progress(); monitor_ota_network_progress(); sample.capture_us = sample.display_us = now - 1000; }
    else if (strstr(scenario, "listener_starting")) monitor_ota_inspection_progress(false);
    else if (strstr(scenario, "uninitialized_services")) services = false;
    else if (!valid) sample.ready = false;
    monitor_ota_health_step(services);
    if (valid) {
        assert(confirmations == (facts.pending ? 1U : 0U));
        assert(watchdog_releases == (confirm_fail ? 0U : 1U)); assert(rejections == (confirm_fail ? 1U : 0U));
        assert(ota_boot_ready() == !confirm_fail);
        assert(strcmp(status().state, confirm_fail ? "failed" : facts.failed_elf[0] ? "rolled_back" : "confirmed") == 0);
        if (facts.failed_elf[0]) assert(strcmp(status().failed_elf, facts.failed_elf) == 0);
        now += 40000000; monitor_ota_health_step(false);
        assert(confirmations == (facts.pending ? 1U : 0U)); /* Exactly one confirmation. */
    } else {
        assert(!ota_boot_ready() && confirmations == 0 && rejections == 0 && watchdog_releases == 0);
        now = 31000000; monitor_ota_health_step(false);
        assert(strcmp(status().state, "failed") == 0 && strcmp(status().reason, "health_deadline") == 0);
        assert(rejections == (facts.pending ? 1U : 0U)); assert(watchdog_releases == (facts.pending ? 0U : 1U));
    }
    assert(locks == 0); return 0;
}
