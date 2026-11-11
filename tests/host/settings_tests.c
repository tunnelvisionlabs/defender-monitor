#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "monitor_settings.h"
#include "fake_settings.h"
#include "inspect_protocol.h"
#include "settings_transfer.h"
#include "settings_fixture.h"

#define ID "0102030405060708090a0b0c0d0e0f10"
static const char *wifi = "{\"ssid\":\"FictionalLab\",\"password\":\"fictional-passphrase\"}";
static char output[3072];

static cJSON *status(void)
{
    assert(monitor_settings_status(output, sizeof(output)) != 0);
    assert(strstr(output, "fictional-passphrase") == NULL);
    assert(strstr(output, "FictionalLab") == NULL);
    assert(strstr(output, "PRIVATE KEY") == NULL);
    assert(strstr(output, "access_token") == NULL);
    return cJSON_Parse(output);
}
static void check_state(const char *name, int revision, bool configured)
{
    cJSON *state = status();
    const cJSON *record = cJSON_GetObjectItemCaseSensitive(state, name);
    assert(cJSON_GetObjectItemCaseSensitive(record, "revision")->valueint == revision);
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "configured")) == configured);
    cJSON_Delete(state);
}
static bool save(unsigned kind, int revision, const char *value)
{
    char input[8193];
    snprintf(input, sizeof(input), "{\"version\":1,\"expected_revision\":%d,\"value\":%s}", revision, value);
    assert(monitor_settings_save(kind, input, strlen(input), output, sizeof(output)) != 0);
    cJSON *result = cJSON_Parse(output);
    const bool success = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result, "saved"));
    assert(!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result, "applied")));
    cJSON_Delete(result);
    return success;
}
static void initialize(void)
{
    monitor_settings_init();
    assert(monitor_settings_bootstrap() == ESP_OK);
    assert(strcmp(fake_settings_stored("monitor_id", "identity"), "v1:" ID) == 0);
}
static void seeded_identity(void)
{
    fake_settings_seed("monitor_id", "identity", "v1:" ID);
}
static void transfer_scenario(void)
{
    settings_transfer_t upload = {0};
    const uint8_t begin[] = {1, 3, 0, 0, 0, 0xc2, 0x41, 0x24, 0x35}; /* CRC32 of abc */
    const uint8_t data[] = {0, 0, 0, 0, 'a', 'b', 'c'};
    assert(settings_transfer_begin(&upload, begin, sizeof(begin), 0));
    assert(!settings_transfer_finish(&upload, 1));
    assert(!settings_transfer_chunk(&upload, data, sizeof(data), 2));
    assert(settings_transfer_begin(&upload, begin, sizeof(begin), 0));
    assert(settings_transfer_chunk(&upload, data, sizeof(data), 1));
    assert(settings_transfer_finish(&upload, 2));
    assert(strcmp(upload.bytes, "abc") == 0);
    settings_transfer_clear(&upload);
    assert(upload.kind == 0 && upload.bytes[0] == 0);
    assert(settings_transfer_begin(&upload, begin, sizeof(begin), 0));
    assert(!settings_transfer_chunk(&upload, data, sizeof(data), 30000000));
    assert(settings_transfer_begin(&upload, begin, sizeof(begin), 0));
    uint8_t wrong[7]; memcpy(wrong, data, sizeof(wrong)); wrong[0] = 1;
    assert(!settings_transfer_chunk(&upload, wrong, sizeof(wrong), 1));
    assert(settings_transfer_begin(&upload, begin, sizeof(begin), 0));
    memcpy(wrong, data, sizeof(wrong)); wrong[6] = 'x';
    assert(settings_transfer_chunk(&upload, wrong, sizeof(wrong), 1));
    assert(!settings_transfer_finish(&upload, 2));
    uint8_t large[9] = {1, 1, 32, 0, 0};
    assert(!settings_transfer_begin(&upload, large, sizeof(large), 0));
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    const char *scenario = argv[1];
    if (strcmp(scenario, "upload_requires_complete_ordered_checked_unexpired_record") == 0) {
        transfer_scenario();
    } else if (strcmp(scenario, "absent_settings_require_explicit_identity") == 0) {
        monitor_settings_init();
        assert(monitor_settings_boot_ready());
        assert(fake_settings_writes == 0);
        assert(!save(1, 0, wifi));
        assert(fake_settings_writes == 0);
        assert(monitor_settings_bootstrap() == ESP_OK);
        assert(monitor_settings_bootstrap() == ESP_OK);
        assert(fake_settings_writes == 1);
    } else if (strcmp(scenario, "initialization_failure_never_erases_or_regenerates") == 0) {
        fake_settings_init_error = ESP_FAIL;
        monitor_settings_init();
        assert(!monitor_settings_boot_ready());
        assert(monitor_settings_bootstrap() == ESP_FAIL);
        assert(!save(1, 0, wifi));
        assert(fake_settings_writes == 0);
    } else if (strcmp(scenario, "failed_identity_save_cannot_regenerate_this_boot") == 0) {
        monitor_settings_init();
        fake_settings_commit_error = ESP_FAIL;
        assert(monitor_settings_bootstrap() == ESP_FAIL);
        fake_settings_commit_error = ESP_OK;
        assert(monitor_settings_bootstrap() == ESP_FAIL);
        assert(fake_settings_writes == 1);
    } else if (strcmp(scenario, "unsupported_or_corrupt_records_are_not_replaced") == 0) {
        fake_settings_seed("monitor_id", "identity", "v2:unknown");
        fake_settings_seed("monitor_cfg", "wifi", "{\"version\":2,\"revision\":1,\"value\":null}");
        monitor_settings_init();
        assert(!monitor_settings_boot_ready());
        assert(monitor_settings_bootstrap() != ESP_OK);
        assert(!save(1, 0, wifi));
        assert(fake_settings_writes == 0);
        assert(strcmp(fake_settings_stored("monitor_id", "identity"), "v2:unknown") == 0);
    } else if (strcmp(scenario, "saved_records_reload_without_identity_change") == 0) {
        seeded_identity();
        fake_settings_seed("monitor_cfg", "wifi", "{\"version\":1,\"revision\":7,\"value\":null}");
        initialize();
        assert(fake_settings_writes == 0);
        check_state("wifi", 7, false);
        assert(save(1, 7, wifi));
        check_state("wifi", 8, true);
    } else if (strcmp(scenario, "unsupported_settings_cannot_be_replaced") == 0) {
        seeded_identity();
        fake_settings_seed("monitor_cfg", "wifi", "{\"version\":2,\"revision\":1,\"value\":null}");
        initialize();
        assert(!save(1, 0, wifi));
        assert(fake_settings_writes == 0);
    } else {
        initialize();
        if (strcmp(scenario, "wifi_only_save_has_no_broker_or_secret_readback") == 0) {
            assert(save(1, 0, wifi));
            check_state("wifi", 1, true);
            check_state("broker", 0, false);
            monitor_wifi_settings_t snapshot;
            monitor_settings_get_wifi(&snapshot);
            assert(snapshot.valid && snapshot.configured && snapshot.revision == 1);
            assert(strcmp(snapshot.ssid, "FictionalLab") == 0);
        } else if (strcmp(scenario, "replacement_preserves_identity_pairing_and_other_settings") == 0) {
            assert(save(3, 0, fixture_pairing));
            char *pair = malloc(8193); assert(pair != NULL);
            strcpy(pair, fake_settings_stored("monitor_cfg", "pairing"));
            assert(save(2, 0, "null"));
            assert(save(1, 0, wifi));
            assert(save(1, 1, "null"));
            assert(strcmp(pair, fake_settings_stored("monitor_cfg", "pairing")) == 0);
            assert(strcmp(fake_settings_stored("monitor_id", "identity"), "v1:" ID) == 0);
            check_state("broker", 1, false);
            free(pair);
        } else if (strcmp(scenario, "invalid_replacements_never_write") == 0) {
            assert(save(1, 0, wifi));
            const unsigned before = fake_settings_writes;
            assert(!save(1, 0, "null")); /* stale compare-and-swap */
            assert(!save(1, 1, "{\"ssid\":\"lab\",\"password\":\"short\"}"));
            assert(!save(1, 1, "{\"ssid\":\"lab\",\"password\":\"long-enough\",\"extra\":1}"));
            assert(!save(1, 1, "{\"ssid\":\"lab\",\"ssid\":\"other\",\"password\":\"long-enough\"}"));
            assert(!save(1, 1, "{\"ssid\":\"lab\\u0000hidden\",\"password\":\"long-enough\"}"));
            assert(!save(2, 0, "{\"host\":\"mqtt.invalid\",\"port\":8883,\"transport\":\"tls\",\"username\":\"\",\"password\":\"\",\"ca\":\"invalid\"}"));
            assert(!save(1, 1, "{\"ssid\":\"123456789012345678901234567890123\",\"password\":\"long-enough\"}"));
            assert(!save(2, 0, "{\"host\":\"-invalid\",\"port\":1883,\"transport\":\"plain\",\"username\":\"\",\"password\":\"\",\"ca\":\"\"}"));
            assert(!save(2, 0, "{\"host\":\"mqtt.invalid\",\"port\":65536,\"transport\":\"plain\",\"username\":\"\",\"password\":\"\",\"ca\":\"\"}"));
            char oversized[8193]; memset(oversized, 'x', sizeof(oversized));
            assert(monitor_settings_save(1, oversized, sizeof(oversized), output, sizeof(output)) != 0);
            assert(strstr(output, "\"accepted\":false") != NULL);
            assert(fake_settings_writes == before);
            check_state("wifi", 1, true);
        } else if (strcmp(scenario, "interrupted_save_preserves_confirmed_record_and_blocks_retry") == 0 ||
                   strcmp(scenario, "failed_blob_write_preserves_confirmed_record") == 0) {
            assert(save(1, 0, wifi));
            if (strcmp(scenario, "failed_blob_write_preserves_confirmed_record") == 0) fake_settings_write_error = ESP_FAIL;
            else fake_settings_commit_error = ESP_FAIL;
            assert(!save(1, 1, "null"));
            assert(strstr(fake_settings_stored("monitor_cfg", "wifi"), "fictional-passphrase") != NULL);
            fake_settings_commit_error = ESP_OK;
            fake_settings_write_error = ESP_OK;
            const unsigned before = fake_settings_writes;
            assert(!save(1, 1, "null"));
            assert(fake_settings_writes == before);
            check_state("wifi", 1, true);
        } else if (strcmp(scenario, "re_pair_changes_access_without_changing_identity") == 0) {
            assert(save(3, 0, fixture_pairing));
            assert(save(1, 0, wifi));
            cJSON *pair = cJSON_Parse(fixture_pairing);
            cJSON_ReplaceItemInObjectCaseSensitive(pair, "access_token", cJSON_CreateString("ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"));
            char *encoded = cJSON_PrintUnformatted(pair);
            assert(save(3, 1, encoded));
            monitor_inspection_access_t access;
            assert(monitor_settings_get_access(&access) == ESP_OK && access.error == ESP_OK);
            assert(access.revision == 2 && monitor_settings_access_revision() == 2);
            assert(strcmp(access.logical_id, ID) == 0);
            assert(strcmp(access.access_token, "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff") == 0);
            free(encoded); cJSON_Delete(pair);
            check_state("pairing", 2, true); check_state("wifi", 1, true);
            assert(strcmp(fake_settings_stored("monitor_id", "identity"), "v1:" ID) == 0);
        } else if (strcmp(scenario, "invalid_certificate_key_or_identity_never_replaces_pairing") == 0) {
            assert(save(3, 0, fixture_pairing));
            const char *fields[] = {"logical_id", "certificate", "private_key", "server_name"};
            const unsigned before = fake_settings_writes;
            for (size_t i = 0; i < 4; ++i) {
                cJSON *pair = cJSON_Parse(fixture_pairing);
                cJSON_ReplaceItemInObjectCaseSensitive(pair, fields[i], cJSON_CreateString("invalid"));
                char *encoded = cJSON_PrintUnformatted(pair);
                assert(!save(3, 1, encoded));
                free(encoded); cJSON_Delete(pair);
            }
            cJSON *pair = cJSON_Parse(fixture_pairing);
            cJSON_ReplaceItemInObjectCaseSensitive(pair, "private_key", cJSON_CreateString(fixture_other_key));
            char *encoded = cJSON_PrintUnformatted(pair);
            assert(!save(3, 1, encoded)); /* Well-formed PEM for a different key. */
            free(encoded); cJSON_Delete(pair);
            assert(fake_settings_writes == before);
        } else { fprintf(stderr, "Unknown scenario: %s\n", scenario); return 2; }
    }
    puts("passed");
    return 0;
}
