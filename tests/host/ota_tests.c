#include "monitor_ota.h"
#include "ota_port.h"
#include "ota_selection.h"
#include "ota_boot_port.h"
#include "monitor_settings.h"
#include "cJSON.h"
#include "ota_fixture.h"
#include "freertos/FreeRTOS.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t flash[8U * 1024U * 1024U], original[sizeof(flash)];
static uint8_t *image;
static size_t image_size, read_offset, written;
static uint32_t running = 0x30000, target = 0x330000, access_revision = 1;
static unsigned opens, begins, writes, finishes, aborts, locks;
static unsigned selections, restarts;
static bool selection_failure;
static int64_t now = 10000000, delay = 1000;
static bool safe = true, connected = true, source_failure, short_source, digest_failure;
static bool first_read_failure, full_first_buffer;
static unsigned wait_reads, waits;
static size_t wait_after;
static bool wait_forever;
static bool finish_failure, readback_failure, changed_selection, change_after_queue;
static void (*yield_hook)(void);
static bool upload_feed, upload_interrupt, upload_corrupt, upload_revoke;
static void feed_upload(void);
static char response[3072];
static cJSON *request;

void *heap_caps_calloc(size_t count, size_t size, unsigned caps) { (void)caps; return calloc(count, size); }
void heap_caps_free(void *memory) { free(memory); }
void fake_enter_critical(portMUX_TYPE *lock) { (void)lock; assert(locks++ == 0); }
void fake_exit_critical(portMUX_TYPE *lock) { (void)lock; assert(locks-- == 1); }
int64_t esp_timer_get_time(void) { return now; }
uint32_t monitor_settings_access_revision(void) { return access_revision; }
const char *monitor_build_contract(void) { return OTA_TEST_CONTRACT; }
void ota_port_identity(char logical[33], char boot[33], char elf[65])
{
    memset(logical, '1', 32); logical[32] = 0;
    memset(boot, '2', 32); boot[32] = 0;
    memset(elf, 'a', 64); elf[64] = 0;
}
esp_err_t ota_port_facts(uint32_t bootloader_size, ota_facts_t *facts)
{
    assert(bootloader_size >= 24 && bootloader_size <= 0x8000);
    memset(facts, 0, sizeof(*facts));
    facts->safe = safe; facts->running = running; facts->target = target; facts->target_size = OTA_MAX_IMAGE;
    strcpy(facts->table_sha256, OTA_TEST_TABLE_SHA); strcpy(facts->bootloader_sha256, OTA_TEST_BOOTLOADER_SHA);
    esp_ota_select_entry_t entries[2];
    memcpy(&entries[0], flash + 0x10000, sizeof(entries[0]));
    memcpy(&entries[1], flash + 0x11000, sizeof(entries[1]));
    assert(ota_selection_fingerprint(entries, running == 0x30000 ? 0 : 1, facts->selection_sha256));
    if (changed_selection) memset(facts->selection_sha256, 'b', 64);
    if (change_after_queue) changed_selection = true;
    return ESP_OK;
}
esp_err_t ota_port_start(void) { return ESP_OK; }
void ota_port_wake(void) {}
bool ota_port_online(void) { return connected; }
unsigned ota_port_stack_free(void) { return 4096; }
esp_err_t ota_boot_port_facts(ota_boot_facts_t *facts) { memset(facts, 0, sizeof(*facts)); facts->confirmed = true; return ESP_OK; }
void ota_boot_port_sample(ota_health_sample_t *sample)
{
    *sample = (ota_health_sample_t){.ready = true, .capture = (uint64_t)now, .display = (uint64_t)now,
                                  .capture_us = now - 1000, .display_us = now - 1000};
}
esp_err_t ota_boot_port_confirm(void) { assert(false); return ESP_FAIL; }
void ota_boot_port_release_watchdog(void) {}
void ota_boot_port_reject(void) { assert(false); }
esp_err_t ota_port_select(uint32_t address)
{
    assert(address == target && address != running); ++selections;
    if (selection_failure) return ESP_FAIL;
    memset(flash + (running == 0x30000 ? 0x11000 : 0x10000), 0x5a, 4096); return ESP_OK;
}
void ota_port_restart(void) { ++restarts; }
esp_err_t ota_port_open(const char *url, const char *cert, const char *name, const char *token, int64_t utc, size_t size)
{
    ++opens;
    assert(strcmp(url, "https://127.0.0.1:8443/application.bin") == 0);
    assert(strcmp(cert, "fictional CA boundary") == 0);
    assert(strncmp(name, "update-", 7) == 0 && strstr(name, ".local"));
    assert(strlen(token) == 64 && utc > 1577836800 && size == image_size);
    return source_failure ? ESP_FAIL : ESP_OK;
}
int ota_port_read(uint8_t *bytes, size_t capacity, unsigned timeout_ms)
{
    assert(timeout_ms > 0 && timeout_ms <= 4000 && capacity <= OTA_CHUNK);
    if (first_read_failure && read_offset == 0) return -1;
    if ((wait_reads || wait_forever) && read_offset >= wait_after) {
        if (wait_reads) --wait_reads;
        ++waits;
        /* SDK EAGAIN consumes no bytes after the native timeout. Preserve the
         * already written prefix while the real worker decides whether to wait. */
        assert(written == read_offset);
        assert(memcmp(flash + target, image, written) == 0);
        now += (int64_t)timeout_ms * 1000;
        return OTA_READ_AGAIN;
    }
    size_t end = short_source ? image_size / 2 : image_size;
    size_t count = end - read_offset;
    if (count > capacity) count = capacity;
    /* Split the app descriptor and later body at a real transport boundary. */
    if (!full_first_buffer || read_offset != 0) {
        if (count > 997) count = 997;
        if (read_offset == 0 && count > 17) count = 17;
    }
    memcpy(bytes, image + read_offset, count);
    if (digest_failure && read_offset > 4096 && count) bytes[0] ^= 1;
    read_offset += count; return (int)count;
}
void ota_port_close(void) {}
esp_err_t ota_port_begin(uint32_t address)
{
    assert(address == target && address != running);
    /* IDF 5.5.5 invalidates the old inactive OTA-data sector when reusing a
     * slot. The current confirmed record remains the fallback throughout. */
    memset(flash + (running == 0x30000 ? 0x11000 : 0x10000), 0xff, 4096);
    ++begins; written = 0; return ESP_OK;
}
esp_err_t ota_port_write(const uint8_t *bytes, size_t length)
{
    assert(written + length <= OTA_MAX_IMAGE); ++writes;
    size_t first = written ? ((written + 4095) / 4096) * 4096 : 0;
    size_t end = ((written + length + 4095) / 4096) * 4096;
    if (end > first) memset(flash + target + first, 0xff, end - first);
    memcpy(flash + target + written, bytes, length); written += length; return ESP_OK;
}
esp_err_t ota_port_finish(void) { ++finishes; return finish_failure ? ESP_FAIL : ESP_OK; }
void ota_port_abort(void) { ++aborts; }
esp_err_t ota_port_readback(uint32_t address, size_t offset, uint8_t *bytes, size_t length)
{
    assert(address == target && offset + length <= written);
    memcpy(bytes, flash + address + offset, length);
    if (readback_failure && length) bytes[0] ^= 1;
    return ESP_OK;
}
void ota_port_yield(void)
{
    now += delay;
    if (yield_hook) { void (*hook)(void) = yield_hook; yield_hook = NULL; hook(); }
    if (upload_feed) feed_upload();
}
static cJSON *command(unsigned operation, const cJSON *value)
{
    char *json = value ? cJSON_PrintUnformatted(value) : NULL;
    assert(monitor_ota_request(operation, json, json ? strlen(json) : 0, response, sizeof(response), access_revision));
    cJSON_free(json);
    assert(strstr(response, "fictional CA") == NULL && strstr(response, "https://") == NULL);
    cJSON *result = cJSON_Parse(response); assert(result); return result;
}
static bool accepted(const cJSON *value) { return cJSON_IsTrue(cJSON_GetObjectItem(value, "accepted")); }
static void expect_state(const char *state)
{
    cJSON *result = command(MONITOR_OTA_STATUS, NULL);
    assert(strcmp(cJSON_GetObjectItem(result, "state")->valuestring, state) == 0); cJSON_Delete(result);
}
static void enqueue(void)
{
    cJSON *result = command(MONITOR_OTA_STAGE, request); assert(accepted(result)); cJSON_Delete(result);
}
static void cancel(void)
{
    cJSON *status = command(MONITOR_OTA_STATUS, NULL), *value = cJSON_CreateObject();
    const char *names[] = {"logical_id", "boot_id", "request_id"};
    for (unsigned i = 0; i < 3; ++i) cJSON_AddStringToObject(value, names[i], cJSON_GetObjectItem(status, names[i])->valuestring);
    cJSON_AddNumberToObject(value, "expected_generation", cJSON_GetObjectItem(status, "generation")->valuedouble);
    cJSON *result = command(MONITOR_OTA_CANCEL, value); assert(accepted(result));
    cJSON_Delete(result); cJSON_Delete(status); cJSON_Delete(value);
}
static const char *upload_id(void) { return cJSON_GetObjectItem(request, "request_id")->valuestring; }
static void enqueue_upload(void)
{
    const char *fields[] = {"url", "source_certificate", "source_token", "utc_s"};
    for (unsigned i = 0; i < 4; ++i) cJSON_DeleteItemFromObject(request, fields[i]);
    cJSON *result = command(MONITOR_OTA_STAGE_UPLOAD, request); assert(accepted(result)); cJSON_Delete(result);
}
static void feed_upload(void)
{
    if (upload_revoke && read_offset > 8192) { ++access_revision; upload_feed = false; return; }
    if (upload_interrupt && read_offset >= image_size / 2) {
        monitor_ota_upload_abort(upload_id(), access_revision); upload_feed = false; return;
    }
    if (read_offset == image_size) {
        assert(monitor_ota_upload_finish(upload_id(), access_revision) == ESP_ERR_NOT_FINISHED);
        return;
    }
    uint8_t bytes[997];
    size_t count = image_size - read_offset;
    if (count > sizeof(bytes)) count = sizeof(bytes);
    if (read_offset == 0) count = 17; /* Split the descriptor across mailbox deliveries. */
    memcpy(bytes, image + read_offset, count);
    if (upload_corrupt && read_offset > 8192) bytes[0] ^= 1;
    esp_err_t result = monitor_ota_upload_write(upload_id(), bytes, count, access_revision);
    assert(result == ESP_OK || result == ESP_ERR_NOT_FINISHED);
    if (result == ESP_OK) read_offset += count;
    memset(bytes, 0xdd, sizeof(bytes)); /* Production must copy before returning. */
}
static void revoke(void) { ++access_revision; }
static void load(const char *path)
{
    FILE *file = fopen(path, "rb"); assert(file);
    assert(fseek(file, 0, SEEK_END) == 0); long size = ftell(file); assert(size > 288 && (unsigned long)size <= OTA_MAX_IMAGE);
    rewind(file); free(image); image_size = (size_t)size; image = malloc(image_size); assert(image);
    assert(fread(image, 1, image_size, file) == image_size); fclose(file);
}
static void protected_unchanged(void)
{
    assert(memcmp(flash, original, 0x10000) == 0);
    const size_t active = running == 0x30000 ? 0x10000 : 0x11000;
    const size_t inactive = running == 0x30000 ? 0x11000 : 0x10000;
    assert(memcmp(flash + active, original + active, 4096) == 0);
    if (begins == 0) assert(memcmp(flash + inactive, original + inactive, 4096) == 0);
    else if (restarts == 0) for (size_t i = 0; i < 4096; ++i) assert(flash[inactive + i] == 0xff);
    assert(memcmp(flash + 0x12000, original + 0x12000, target - 0x12000) == 0);
    assert(memcmp(flash + target + OTA_MAX_IMAGE, original + target + OTA_MAX_IMAGE,
                  sizeof(flash) - target - OTA_MAX_IMAGE) == 0);
}
static void selection_case(const char *scenario)
{
    /* Selection/CRC validity is supplied by the SDK caller. Exercise the
     * production binding after that decision, using its real record type. */
    esp_ota_select_entry_t entries[2] = {{.ota_seq = 3, .ota_state = ESP_OTA_IMG_VALID},
                                         {.ota_seq = 2, .ota_state = ESP_OTA_IMG_VALID}};
    char before[65], after[65];
    assert(ota_selection_fingerprint(entries, 0, before));
    if (strcmp(scenario, "selection_inactive_erasure_preserves_active_guard") == 0) {
        memset(&entries[1], 0xff, sizeof(entries[1]));
        assert(ota_selection_fingerprint(entries, 0, after));
        assert(strcmp(before, after) == 0);
    } else if (strcmp(scenario, "selection_active_record_or_index_change_changes_guard") == 0) {
        entries[0].ota_seq += 2;
        assert(ota_selection_fingerprint(entries, 0, after));
        assert(strcmp(before, after) != 0);
        entries[1] = entries[0];
        assert(ota_selection_fingerprint(entries, 1, before));
        assert(strcmp(before, after) != 0);
        entries[0].ota_state = ESP_OTA_IMG_PENDING_VERIFY;
        assert(ota_selection_fingerprint(entries, 0, before));
        assert(strcmp(before, after) != 0);
    } else {
        assert(strcmp(scenario, "selection_initial_and_invalid_inputs_are_explicit") == 0);
        assert(!ota_selection_fingerprint(entries, -1, after) && after[0] == 0);
        memset(entries, 0xff, sizeof(entries));
        assert(ota_selection_fingerprint(entries, -1, after));
        assert(!ota_selection_fingerprint(entries, 2, after) && after[0] == 0);
        assert(!ota_selection_fingerprint(NULL, 0, after) && after[0] == 0);
        assert(!ota_selection_fingerprint(entries, 0, NULL));
    }
}
int main(int argc, char **argv)
{
    assert(argc == 2); const char *scenario = argv[1];
    if (strncmp(scenario, "selection_", 10) == 0) { selection_case(scenario); return 0; }
    load(OTA_TEST_IMAGE);
    memset(flash, 0xa5, sizeof(flash)); memcpy(original, flash, sizeof(flash));
    request = cJSON_Parse(OTA_TEST_REQUEST); assert(request); assert(monitor_ota_init() == ESP_OK);
    monitor_ota_boot_begin();
    if (strcmp(scenario, "pending_startup_cannot_start_staging") == 0) {
        cJSON *result = command(MONITOR_OTA_STAGE, request); assert(!accepted(result)); cJSON_Delete(result);
        assert(begins == 0 && selections == 0); cJSON_Delete(request); free(image); return 0;
    }
    monitor_ota_step(); monitor_ota_network_progress(); monitor_ota_inspection_progress(true); monitor_ota_health_step(true);
    now += 2100000; monitor_ota_step(); monitor_ota_network_progress(); monitor_ota_inspection_progress(true); monitor_ota_health_step(true);
    assert(monitor_ota_mutations_allowed());
    if (strncmp(scenario, "upload_", 7) == 0) {
        enqueue_upload();
        assert(monitor_ota_upload_begin("00000000000000000000000000000000", image_size, access_revision) != ESP_OK);
        assert(monitor_ota_upload_begin(upload_id(), image_size - 1, access_revision) != ESP_OK);
        assert(monitor_ota_upload_begin(upload_id(), image_size, access_revision + 1) != ESP_OK);
        assert(monitor_ota_upload_begin(upload_id(), image_size, access_revision) == ESP_OK);
        assert(monitor_ota_upload_begin(upload_id(), image_size, access_revision) != ESP_OK);
        assert(monitor_ota_upload_finish(upload_id(), access_revision) != ESP_OK);
        if (strcmp(scenario, "upload_mailbox_backpressure_consumes_no_extra_bytes") == 0) {
            assert(monitor_ota_upload_write(upload_id(), image, 288, access_revision) == ESP_OK);
            assert(monitor_ota_upload_write(upload_id(), image, 288, access_revision) == ESP_ERR_NOT_FINISHED);
            assert(monitor_ota_upload_write(upload_id(), image, MONITOR_OTA_UPLOAD_CHUNK + 1, access_revision) == ESP_ERR_INVALID_ARG);
            monitor_ota_upload_abort(upload_id(), access_revision);
            monitor_ota_step(); expect_state("failed"); assert(begins == 0);
        } else {
            upload_feed = true;
            if (strcmp(scenario, "upload_interruption_aborts_without_boot_selection") == 0) upload_interrupt = true;
            else if (strcmp(scenario, "upload_digest_failure_cannot_stage") == 0) upload_corrupt = true;
            else if (strcmp(scenario, "upload_pairing_revocation_aborts_writer") == 0) upload_revoke = true;
            else if (strcmp(scenario, "upload_missing_sender_expires_without_flash") == 0) upload_feed = false;
            else assert(strcmp(scenario, "upload_stream_verifies_copied_bytes_without_outbound_connection") == 0);
            monitor_ota_step();
            const bool success = upload_feed && !upload_interrupt && !upload_corrupt && !upload_revoke;
            expect_state(success ? "staged" : "failed");
            if (success) {
                assert(written == image_size && memcmp(flash + target, image, image_size) == 0);
                assert(monitor_ota_upload_finish(upload_id(), access_revision) == ESP_OK);
            } else if (upload_interrupt || upload_corrupt || upload_revoke) assert(aborts == 1);
            else assert(begins == 0 && now >= 180000000);
        }
        assert(opens == 0 && selections == 0 && restarts == 0);
        protected_unchanged();
    } else if (strcmp(scenario, "unconfirmed_running_image_cannot_overwrite_fallback") == 0) {
        safe = false; cJSON *result = command(MONITOR_OTA_STAGE, request); assert(!accepted(result)); cJSON_Delete(result);
        assert(opens == 0 && begins == 0); expect_state("idle");
    } else if (strcmp(scenario, "wrong_target_boot_or_generation_cannot_start_transfer") == 0) {
        const char *fields[] = {"logical_id", "boot_id", "expected_generation"};
        for (unsigned i = 0; i < 3; ++i) {
            cJSON *bad = cJSON_Duplicate(request, true);
            if (i == 2) cJSON_SetNumberValue(cJSON_GetObjectItem(bad, fields[i]), 1);
            else cJSON_SetValuestring(cJSON_GetObjectItem(bad, fields[i]), "ffffffffffffffffffffffffffffffff");
            cJSON *result = command(MONITOR_OTA_STAGE, bad); assert(!accepted(result)); cJSON_Delete(result); cJSON_Delete(bad);
        }
        assert(opens == 0 && begins == 0);
    } else if (strcmp(scenario, "incompatible_contract_table_or_bootloader_never_erases") == 0) {
        const char *fields[] = {"partition_table_sha256", "bootloader_sha256"};
        for (unsigned i = 0; i < 2; ++i) {
            cJSON *bad = cJSON_Duplicate(request, true);
            cJSON_SetValuestring(cJSON_GetObjectItem(cJSON_GetObjectItem(bad, "candidate"), fields[i]),
                                 "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
            cJSON *result = command(MONITOR_OTA_STAGE, bad); assert(!accepted(result)); cJSON_Delete(result); cJSON_Delete(bad);
        }
        cJSON_SetNumberValue(cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(request, "candidate"), "contract"), "storage_abi"), 2);
        cJSON *result = command(MONITOR_OTA_STAGE, request); assert(!accepted(result)); cJSON_Delete(result);
        assert(opens == 0 && begins == 0);
    } else if (strcmp(scenario, "small_reply_and_unauthorized_owner_cannot_queue") == 0) {
        assert(monitor_ota_request(MONITOR_OTA_STAGE, OTA_TEST_REQUEST, strlen(OTA_TEST_REQUEST), response, 16, 1) == 0);
        assert(monitor_ota_request(MONITOR_OTA_STAGE, OTA_TEST_REQUEST, strlen(OTA_TEST_REQUEST), response, sizeof(response), 2));
        assert(strstr(response, "\"accepted\":false")); expect_state("idle"); assert(opens == 0);
    } else if (strcmp(scenario, "malformed_json_or_source_cannot_queue_work") == 0) {
        const char *bad[] = {"{} trailing", "{\"logical_id\":\"\\u0000\"}", "[[[[[[[]]]]]]]"};
        for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
            assert(monitor_ota_request(MONITOR_OTA_STAGE, bad[i], strlen(bad[i]), response, sizeof(response), 1));
            assert(strstr(response, "\"accepted\":false"));
        }
        const char *urls[] = {"http://127.0.0.1:8443/application.bin", "https://127.0.0.1:8443/private", "https://user:secret@127.0.0.1:8443/application.bin"};
        for (unsigned i = 0; i < sizeof(urls) / sizeof(urls[0]); ++i) {
            cJSON *bad_request = cJSON_Duplicate(request, true);
            cJSON_SetValuestring(cJSON_GetObjectItem(bad_request, "url"), urls[i]);
            cJSON *result = command(MONITOR_OTA_STAGE, bad_request); assert(!accepted(result));
            cJSON_Delete(result); cJSON_Delete(bad_request);
        }
        cJSON_AddNumberToObject(request, "expected_generation", 0);
        cJSON *result = command(MONITOR_OTA_STAGE, request); assert(!accepted(result)); cJSON_Delete(result);
        assert(begins == 0 && opens == 0); expect_state("idle");
    } else {
        if (strcmp(scenario, "alternate_running_slot_preserves_confirmed_image") == 0) { running = 0x330000; target = 0x30000; }
        if (strcmp(scenario, "tls_or_source_rejection_never_erases") == 0) source_failure = true;
        if (strcmp(scenario, "wrong_image_identity_never_erases") == 0)
            cJSON_SetValuestring(cJSON_GetObjectItem(cJSON_GetObjectItem(request, "candidate"), "elf_sha256"),
                                 "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
        if (strcmp(scenario, "truncated_transfer_aborts_without_readiness") == 0) short_source = true;
        if (strcmp(scenario, "bad_digest_aborts_without_native_finish") == 0) digest_failure = true;
        if (strcmp(scenario, "native_validation_failure_is_not_staged") == 0) finish_failure = true;
        if (strcmp(scenario, "corrupt_flash_readback_is_not_staged") == 0) readback_failure = true;
        if (strcmp(scenario, "pairing_revocation_aborts_transfer") == 0) yield_hook = revoke;
        if (strcmp(scenario, "cancellation_aborts_transfer") == 0) yield_hook = cancel;
        if (strcmp(scenario, "total_deadline_does_not_stage_partial_image") == 0) delay = 2000000;
        if (strcmp(scenario, "embedded_contract_must_match_authorized_metadata") == 0) {
            load(OTA_TEST_BAD_CONTRACT);
            cJSON *candidate = cJSON_GetObjectItem(request, "candidate");
            cJSON_SetValuestring(cJSON_GetObjectItem(candidate, "sha256"), OTA_TEST_BAD_SHA);
            cJSON_SetNumberValue(cJSON_GetObjectItem(candidate, "size"), (double)image_size);
        }
        if (strcmp(scenario, "initial_body_read_failure_never_erases") == 0) first_read_failure = true;
        if (strcmp(scenario, "full_first_buffer_stages_only_inactive_slot") == 0) full_first_buffer = true;
        const bool initial_wait = strcmp(scenario, "initial_body_timeout_continues_same_transfer") == 0;
        const bool middle_wait = strcmp(scenario, "mid_transfer_timeout_preserves_written_prefix") == 0;
        const bool initial_expiry = strcmp(scenario, "repeated_initial_timeouts_expire_without_erasing") == 0;
        const bool middle_expiry = strcmp(scenario, "repeated_mid_transfer_timeouts_abort_without_readiness") == 0;
        const bool wait_cancel = strcmp(scenario, "cancellation_during_body_wait_never_erases") == 0;
        const bool wait_revoke = strcmp(scenario, "pairing_revocation_during_body_wait_never_erases") == 0;
        if (initial_wait || middle_wait || wait_cancel || wait_revoke) wait_reads = 2;
        if (middle_wait || middle_expiry) wait_after = 8192;
        if (initial_expiry || middle_expiry) wait_forever = true;
        if (wait_cancel) yield_hook = cancel;
        if (wait_revoke) yield_hook = revoke;
        enqueue();
        if (strcmp(scenario, "duplicate_and_overlapping_requests_do_not_restart_transfer") == 0) {
            enqueue();
            cJSON *overlap = cJSON_Duplicate(request, true);
            cJSON_SetValuestring(cJSON_GetObjectItem(overlap, "request_id"), "ffffffffffffffffffffffffffffffff");
            cJSON *result = command(MONITOR_OTA_STAGE, overlap); assert(!accepted(result)); cJSON_Delete(result); cJSON_Delete(overlap);
            cJSON *changed = cJSON_Duplicate(request, true);
            cJSON_SetValuestring(cJSON_GetObjectItem(changed, "source_token"),
                                 "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
            result = command(MONITOR_OTA_STAGE, changed); assert(!accepted(result)); cJSON_Delete(result); cJSON_Delete(changed);
        }
        if (strcmp(scenario, "queued_target_change_prevents_flash_write") == 0) changed_selection = true;
        if (strcmp(scenario, "queued_pairing_change_prevents_transfer") == 0) ++access_revision;
        if (strcmp(scenario, "queued_cancellation_never_connects") == 0) cancel();
        const int64_t transfer_started = now;
        monitor_ota_step();
        const bool success = strcmp(scenario, "valid_image_stages_only_inactive_slot") == 0 ||
                             strcmp(scenario, "full_first_buffer_stages_only_inactive_slot") == 0 ||
                             initial_wait || middle_wait ||
                             strcmp(scenario, "alternate_running_slot_preserves_confirmed_image") == 0 ||
                             strcmp(scenario, "new_pairing_invalidates_completed_stage") == 0 ||
                             strcmp(scenario, "cancelling_completed_stage_removes_readiness") == 0 ||
                             strcmp(scenario, "duplicate_and_overlapping_requests_do_not_restart_transfer") == 0 ||
                             strncmp(scenario, "activation_", 11) == 0;
        if (success) {
            expect_state("staged"); assert(begins == 1 && finishes == 1 && aborts == 0);
            assert(memcmp(flash + target, image, image_size) == 0);
            if (initial_wait || middle_wait) assert(opens == 1 && waits == 2 && wait_reads == 0);
            enqueue(); monitor_ota_step(); assert(begins == 1);
            now = (now / 4000000 + 1) * 4000000;
            char title[25], detail[25]; assert(monitor_ota_display(title, detail)); assert(strcmp(title, "OTA STAGED") == 0);
            assert(strncmp(detail, "100% AAAAAA>", 12) == 0);
            now += 2000000; assert(!monitor_ota_display(title, detail)); expect_state("staged");
            if (strcmp(scenario, "new_pairing_invalidates_completed_stage") == 0) { ++access_revision; expect_state("failed"); }
            if (strcmp(scenario, "cancelling_completed_stage_removes_readiness") == 0) { cancel(); expect_state("cancelled"); }
            if (strncmp(scenario, "activation_", 11) == 0) {
                cJSON *status = command(MONITOR_OTA_STATUS, NULL), *value = cJSON_CreateObject();
                const char *names[] = {"logical_id", "boot_id", "request_id", "candidate_elf_sha256"};
                for (unsigned i = 0; i < 4; ++i) cJSON_AddStringToObject(value, names[i], cJSON_GetObjectItem(status, names[i])->valuestring);
                cJSON_AddNumberToObject(value, "expected_generation", cJSON_GetObjectItem(status, "generation")->valuedouble);
                const bool wrong = strstr(scenario, "wrong_candidate") != NULL;
                if (wrong) cJSON_SetValuestring(cJSON_GetObjectItem(value, "candidate_elf_sha256"), "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
                cJSON *result = command(MONITOR_OTA_ACTIVATE, value); assert(accepted(result) != wrong); cJSON_Delete(result);
                if (strstr(scenario, "corrupt_readback")) readback_failure = true;
                if (strstr(scenario, "changed_selection")) changed_selection = true;
                if (strstr(scenario, "revoked_pairing")) ++access_revision;
                if (strstr(scenario, "native_selection_failure")) selection_failure = true;
                if (strstr(scenario, "wifi_loss")) connected = false;
                if (strstr(scenario, "blocks_overlapping")) {
                    result = command(MONITOR_OTA_STAGE, request); assert(!accepted(result)); cJSON_Delete(result);
                    result = command(MONITOR_OTA_CANCEL, value); assert(!accepted(result)); cJSON_Delete(result);
                    result = command(MONITOR_OTA_ACTIVATE, value); assert(!accepted(result)); cJSON_Delete(result);
                    assert(!monitor_ota_mutations_allowed());
                }
                monitor_ota_step();
                const bool failure = wrong || readback_failure || changed_selection || selection_failure || access_revision != 1;
                assert(restarts == (failure ? 0U : 1U));
                assert(selections == ((!failure || selection_failure) ? 1U : 0U));
                expect_state(wrong ? "staged" : failure ? "failed" : "restarting");
                assert(begins == 1 && finishes == 1); /* Activation never rewrites the image. */
                cJSON_Delete(status); cJSON_Delete(value);
            }
        } else {
            expect_state(strstr(scenario, "cancellation") ? "cancelled" : "failed");
            if (first_read_failure) {
                cJSON *status = command(MONITOR_OTA_STATUS, NULL);
                assert(strcmp(cJSON_GetObjectItem(status, "error")->valuestring, "candidate_header_read") == 0);
                assert(begins == 0 && writes == 0);
                cJSON_Delete(status);
            }
            if (source_failure || strstr(scenario, "queued_") || strstr(scenario, "tls_")) assert(begins == 0);
            if (initial_expiry || middle_expiry) {
                assert(now - transfer_started >= OTA_DEADLINE_US && now - transfer_started < OTA_DEADLINE_US + 5000000);
                assert(opens == 1 && waits > 0 && finishes == 0 && restarts == 0);
                assert(begins == (middle_expiry ? 1U : 0U) && aborts == begins);
            }
            if (wait_cancel || wait_revoke) assert(opens == 1 && waits == 1 && begins == 0 && writes == 0);
            if (strcmp(scenario, "wrong_image_identity_never_erases") == 0) assert(begins == 0);
            if (short_source || digest_failure || yield_hook == revoke) assert(finishes == 0);
        }
        protected_unchanged();
    }
    assert(locks == 0); cJSON_Delete(request); free(image); return 0;
}
