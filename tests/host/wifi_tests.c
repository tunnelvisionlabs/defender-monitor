#include "monitor_wifi.h"
#include "fake_wifi.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static monitor_wifi_status_t state(void)
{
    monitor_wifi_status_t status;
    monitor_wifi_get_status(&status);
    char json[512];
    assert(monitor_wifi_status_json(json, sizeof(json)) != 0);
    assert(strstr(json, "FictionalLab") == NULL && strstr(json, "fictional-password") == NULL);
    return status;
}
static void configured(void)
{
    fake_wifi.settings.configured = true;
    fake_wifi.settings.revision = 1;
    strcpy(fake_wifi.settings.ssid, "FictionalLab");
    strcpy(fake_wifi.settings.password, "fictional-password");
}
static void start(void)
{
    assert(monitor_wifi_init() == ESP_OK);
    monitor_wifi_step();
    monitor_wifi_step();
}
static void connected(void)
{
    fake_wifi_event(WIFI_PORT_ASSOCIATED, 0, NULL);
    fake_wifi_event(WIFI_PORT_ADDRESS, 0, "192.0.2.10");
    monitor_wifi_step();
    assert(state().state == MONITOR_WIFI_CONNECTED);
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    fake_wifi_reset();
    const char *scenario = argv[1];
    if (strcmp(scenario, "missing_settings_need_setup_without_radio_connection") == 0) {
        start();
        assert(state().state == MONITOR_WIFI_SETUP && fake_wifi.starts == 0);
    } else if (strcmp(scenario, "invalid_storage_stays_visible_without_connecting") == 0) {
        fake_wifi.settings.valid = false;
        start();
        assert(state().state == MONITOR_WIFI_FAILURE && fake_wifi.starts == 0);
        assert(strcmp(state().stage, "settings_invalid") == 0);
    } else if (strcmp(scenario, "driver_failure_does_not_claim_setup_or_connection") == 0) {
        fake_wifi.init_error = ESP_FAIL;
        assert(monitor_wifi_init() == ESP_FAIL);
        monitor_wifi_step();
        assert(strcmp(state().stage, "driver_init_failed") == 0);
        assert(fake_wifi.starts == 0);
    } else {
        configured();
        if (strcmp(scenario, "start_timeout_restarts_with_bounded_failure_feedback") == 0) fake_wifi.auto_start = false;
        if (strcmp(scenario, "apply_failure_does_not_confirm_revision_and_retries") == 0) fake_wifi.configure_error = ESP_FAIL;
        start();
        if (strcmp(scenario, "wifi_only_startup_requires_association_and_address") == 0) {
            assert(state().state == MONITOR_WIFI_CONNECTING && fake_wifi.connects == 1);
            fake_wifi_event(WIFI_PORT_ADDRESS, 0, "192.0.2.9");
            monitor_wifi_step();
            assert(state().state == MONITOR_WIFI_CONNECTING && state().address[0] == 0);
            connected();
            assert(strcmp(state().address, "192.0.2.10") == 0);
            assert(state().saved_revision == 1 && state().applied_revision == 1);
        } else if (strcmp(scenario, "wrong_credentials_retry_with_capped_backoff") == 0) {
            for (unsigned i = 0; i < 20; ++i) {
                fake_wifi_event(WIFI_PORT_DISCONNECTED, 202, NULL);
                monitor_wifi_step();
                assert(strcmp(state().stage, "authentication_failed") == 0);
                const unsigned delay = state().retry_in_ms;
                assert(delay >= 1000 && delay <= 30000);
                const unsigned attempts = fake_wifi.connects;
                fake_wifi.now_us += (int64_t)delay * 1000 - 1;
                monitor_wifi_step(); assert(fake_wifi.connects == attempts);
                ++fake_wifi.now_us;
                monitor_wifi_step(); assert(fake_wifi.connects == attempts + 1);
            }
        } else if (strcmp(scenario, "unavailable_ap_has_actionable_redacted_feedback") == 0) {
            fake_wifi_event(WIFI_PORT_DISCONNECTED, 201, NULL);
            monitor_wifi_step();
            assert(strcmp(state().stage, "ap_unavailable") == 0 && state().address[0] == 0);
        } else if (strcmp(scenario, "address_timeout_disconnects_before_retry") == 0) {
            fake_wifi_event(WIFI_PORT_ASSOCIATED, 0, NULL);
            monitor_wifi_step();
            fake_wifi.now_us += 20000000;
            monitor_wifi_step();
            assert(strcmp(state().stage, "address_timeout") == 0 && fake_wifi.disconnects == 1);
            fake_wifi_event(WIFI_PORT_ADDRESS, 0, "192.0.2.99");
            monitor_wifi_step();
            assert(state().state == MONITOR_WIFI_FAILURE && state().address[0] == 0);
        } else if (strcmp(scenario, "association_timeout_recovers_after_retry") == 0) {
            fake_wifi.now_us += 20000000;
            monitor_wifi_step();
            assert(strcmp(state().stage, "association_timeout") == 0);
            fake_wifi.now_us += 1000000; monitor_wifi_step(); connected();
        } else if (strcmp(scenario, "network_loss_clears_address_and_recovers") == 0) {
            connected();
            fake_wifi_event(WIFI_PORT_DISCONNECTED, 200, NULL);
            monitor_wifi_step(); assert(state().address[0] == 0);
            fake_wifi.now_us += 1000000; monitor_wifi_step(); connected();
        } else if (strcmp(scenario, "unexpected_station_stop_cannot_remain_connected") == 0) {
            connected(); fake_wifi.running = false;
            fake_wifi_event(WIFI_PORT_STOPPED, 0, NULL); monitor_wifi_step();
            assert(state().state == MONITOR_WIFI_FAILURE && state().address[0] == 0);
            assert(strcmp(state().stage, "station_stopped") == 0);
        } else if (strcmp(scenario, "offline_reconnect_preserves_settings_and_clears_address") == 0) {
            connected(); monitor_wifi_request_reconnect(); monitor_wifi_step();
            assert(strcmp(state().stage, "reconnect_requested") == 0);
            assert(state().address[0] == 0 && state().applied_revision == 1);
            assert(fake_wifi.disconnects == 1);
            fake_wifi.now_us += 1000000; monitor_wifi_step(); connected();
        } else if (strcmp(scenario, "address_loss_requires_new_address") == 0) {
            connected();
            fake_wifi_event(WIFI_PORT_ADDRESS_LOST, 0, NULL);
            monitor_wifi_step();
            assert(state().state == MONITOR_WIFI_CONNECTING && state().address[0] == 0);
            fake_wifi_event(WIFI_PORT_ADDRESS, 0, "192.0.2.11"); monitor_wifi_step();
            assert(strcmp(state().address, "192.0.2.11") == 0);
        } else if (strcmp(scenario, "changed_settings_wait_for_stop_and_apply_latest_snapshot") == 0) {
            connected();
            fake_wifi.auto_stop = false;
            fake_wifi.settings.revision = 2;
            monitor_wifi_step(); assert(fake_wifi.stops == 1 && state().address[0] == 0);
            fake_wifi.settings.revision = 3;
            strcpy(fake_wifi.settings.ssid, "FictionalLatest");
            fake_wifi_event(WIFI_PORT_ADDRESS, 0, "192.0.2.99"); monitor_wifi_step();
            assert(state().address[0] == 0 && state().applied_revision == 1);
            fake_wifi_event(WIFI_PORT_STOPPED, 0, NULL); monitor_wifi_step(); monitor_wifi_step();
            assert(state().applied_revision == 3 && strcmp(fake_wifi.applied.ssid, "FictionalLatest") == 0);
            connected();
        } else if (strcmp(scenario, "unconfigure_stops_radio_without_identity_or_pairing_mutation") == 0) {
            connected();
            fake_wifi.settings.revision = 2; fake_wifi.settings.configured = false;
            monitor_wifi_step(); monitor_wifi_step();
            assert(state().state == MONITOR_WIFI_SETUP && !fake_wifi.running);
            assert(state().applied_revision == 2 && state().address[0] == 0);
        } else if (strcmp(scenario, "stop_timeout_is_failure_instead_of_applying_over_live_radio") == 0) {
            connected(); fake_wifi.auto_stop = false;
            fake_wifi.settings.revision = 2;
            monitor_wifi_step(); fake_wifi.now_us += 5000000; monitor_wifi_step();
            assert(strcmp(state().stage, "stop_timeout") == 0);
            assert(fake_wifi.starts == 1 && state().applied_revision == 1);
        } else if (strcmp(scenario, "event_overflow_invalidates_connected_status") == 0) {
            connected();
            for (unsigned i = 0; i < 9; ++i) fake_wifi_event(WIFI_PORT_ADDRESS, 0, "192.0.2.10");
            monitor_wifi_step();
            assert(state().state == MONITOR_WIFI_FAILURE && state().address[0] == 0);
            assert(strcmp(state().stage, "event_overflow") == 0);
        } else if (strcmp(scenario, "start_timeout_restarts_with_bounded_failure_feedback") == 0) {
            fake_wifi.now_us += 5000000; monitor_wifi_step(); monitor_wifi_step();
            assert(strcmp(state().stage, "start_timeout") == 0);
            assert(state().state == MONITOR_WIFI_FAILURE && !fake_wifi.running);
        } else if (strcmp(scenario, "apply_failure_does_not_confirm_revision_and_retries") == 0) {
            assert(strcmp(state().stage, "apply_failed") == 0 && state().applied_revision == 0);
            fake_wifi.configure_error = ESP_OK;
            fake_wifi.now_us += 1000000; monitor_wifi_step(); monitor_wifi_step(); monitor_wifi_step();
            connected();
        } else { fprintf(stderr, "Unknown scenario: %s\n", scenario); return 2; }
    }
    puts("passed");
    return 0;
}
