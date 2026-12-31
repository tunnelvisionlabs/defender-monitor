#include "monitor_ota.h"
#include "ota_port.h"
#include "ota_boot_port.h"
#include "monitor_build.h"
#include "monitor_settings.h"
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "mbedtls/sha256.h"

typedef struct {
    char id[33], logical[33], boot[33], url[129], certificate[1201], token[65];
    char elf[65], sha[65], version[32], idf[32], bootloader_sha[65], table_sha[65];
    char contract[513];
    uint32_t size, bootloader_size, generation, access_revision;
    int64_t utc_s;
    bool upload;
    uint8_t request_digest[32];
    ota_facts_t facts;
} stage_t;
typedef struct {
    stage_t stage;
    uint8_t bytes[OTA_CHUNK];
    uint8_t upload_bytes[MONITOR_OTA_UPLOAD_CHUNK];
} workspace_t;
static workspace_t *s_work;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static const char *s_state = "unavailable", *s_error = "not_initialized";
static uint32_t s_generation, s_received;
static bool s_busy, s_cancel, s_activating;
/* Single HTTPS producer / OTA-worker consumer. Copies never hold s_lock. */
static enum { UPLOAD_EMPTY, UPLOAD_WRITING, UPLOAD_READY, UPLOAD_READING } s_upload_slot;
static bool s_upload_claimed, s_upload_eof, s_upload_failed;
static size_t s_upload_count, s_upload_offset, s_upload_accepted;

bool monitor_ota_mutations_allowed(void)
{
    if (!ota_boot_ready()) return false;
    portENTER_CRITICAL(&s_lock); const bool allowed = !s_activating; portEXIT_CRITICAL(&s_lock);
    return allowed;
}

static bool hex(const char *text, size_t length)
{
    if (text == NULL || strlen(text) != length) return false;
    for (size_t i = 0; i < length; ++i)
        if (!((text[i] >= '0' && text[i] <= '9') || (text[i] >= 'a' && text[i] <= 'f'))) return false;
    return true;
}
static bool keys(const cJSON *object, const char *const *names, unsigned count)
{
    if (!cJSON_IsObject(object) || cJSON_GetArraySize(object) != (int)count) return false;
    for (unsigned i = 0; i < count; ++i) {
        unsigned found = 0;
        for (const cJSON *item = object->child; item != NULL; item = item->next)
            if (item->string != NULL && strcmp(item->string, names[i]) == 0) ++found;
        if (found != 1) return false;
    }
    return true;
}
static cJSON *parse(const char *input, size_t length)
{
    if (input == NULL || length == 0 || length > MONITOR_OTA_JSON_MAX || memchr(input, 0, length)) return NULL;
    bool quoted = false, escaped = false;
    unsigned depth = 0, nodes = 1;
    for (size_t i = 0; i < length; ++i) {
        char ch = input[i];
        if (i + 6 <= length && memcmp(input + i, "\\u0000", 6) == 0) return NULL;
        if (quoted) {
            if (escaped) escaped = false;
            else if (ch == '\\') escaped = true;
            else if (ch == '"') quoted = false;
        } else if (ch == '"') quoted = true;
        else if (ch == '{' || ch == '[') { if (++depth > 4 || ++nodes > 64) return NULL; }
        else if (ch == '}' || ch == ']') { if (depth == 0) return NULL; --depth; }
        else if (ch == ',' && ++nodes > 64) return NULL;
    }
    if (depth || quoted) return NULL;
    const char *end = NULL;
    cJSON *root = cJSON_ParseWithLengthOpts(input, length, &end, false);
    if (root == NULL) return NULL;
    while (end < input + length && (*end == ' ' || *end == '\r' || *end == '\n' || *end == '\t')) ++end;
    if (end != input + length) { cJSON_Delete(root); return NULL; }
    return root;
}
static const cJSON *item(const cJSON *object, const char *name) { return cJSON_GetObjectItemCaseSensitive(object, name); }
static bool text(const cJSON *object, const char *name, char *output, size_t capacity)
{
    const cJSON *value = item(object, name);
    if (!cJSON_IsString(value) || value->valuestring[0] == 0 || strlen(value->valuestring) >= capacity) return false;
    strcpy(output, value->valuestring); return true;
}
static bool number(const cJSON *object, const char *name, uint32_t maximum, uint32_t *output)
{
    const cJSON *value = item(object, name);
    if (!cJSON_IsNumber(value) || !isfinite(value->valuedouble) || value->valuedouble < 0 ||
        value->valuedouble > maximum || (double)(uint32_t)value->valuedouble != value->valuedouble) return false;
    *output = (uint32_t)value->valuedouble; return true;
}
static bool url_valid(const char *url)
{
    unsigned a, b, c, d, port; int used = 0;
    if (sscanf(url, "https://%3u.%3u.%3u.%3u:%5u/application.bin%n", &a, &b, &c, &d, &port, &used) != 5 ||
        !used || url[used] != 0 || a > 255 || b > 255 || c > 255 || d > 255 || port == 0 || port > 65535) return false;
    char canonical[129];
    snprintf(canonical, sizeof(canonical), "https://%u.%u.%u.%u:%u/application.bin", a, b, c, d, port);
    return strcmp(url, canonical) == 0;
}
static bool compatible(const cJSON *candidate)
{
    static const char *const names[] = {"version", "hardware_profile", "layout_id", "storage_abi", "rollback_bootloader", "boot_health"};
    if (!keys(candidate, names, 6) || !cJSON_IsTrue(item(candidate, "rollback_bootloader"))) return false;
    cJSON *current = parse(monitor_build_contract(), strlen(monitor_build_contract()));
    bool valid = current != NULL;
    for (unsigned i = 1; valid && i < 6; ++i)
        valid = cJSON_Compare(item(current, names[i]), item(candidate, names[i]), true);
    cJSON_Delete(current); return valid;
}
static bool stage_parse(const cJSON *root, stage_t *stage, bool upload)
{
    static const char *const names[] = {"logical_id", "boot_id", "expected_generation", "request_id", "url",
        "source_certificate", "source_token", "utc_s", "candidate"};
    static const char *const candidate_names[] = {"contract", "elf_sha256", "sha256", "size", "idf",
        "partition_table_sha256", "bootloader_sha256", "bootloader_size"};
    static const char *const upload_names[] = {"logical_id", "boot_id", "expected_generation", "request_id", "candidate"};
    const cJSON *candidate = item(root, "candidate"), *contract = item(candidate, "contract");
    uint32_t utc = 0;
    if (!(upload ? keys(root, upload_names, 5) : keys(root, names, 9)) || !keys(candidate, candidate_names, 8) || !compatible(contract) ||
        !text(root, "logical_id", stage->logical, sizeof(stage->logical)) || !hex(stage->logical, 32) ||
        !text(root, "boot_id", stage->boot, sizeof(stage->boot)) || !hex(stage->boot, 32) ||
        !text(root, "request_id", stage->id, sizeof(stage->id)) || !hex(stage->id, 32) ||
        !number(root, "expected_generation", UINT32_MAX - 1, &stage->generation) ||
        (!upload && (!text(root, "url", stage->url, sizeof(stage->url)) || !url_valid(stage->url) ||
        !text(root, "source_certificate", stage->certificate, sizeof(stage->certificate)) ||
        !text(root, "source_token", stage->token, sizeof(stage->token)) || !hex(stage->token, 64) ||
        !number(root, "utc_s", UINT32_MAX, &utc) || utc < 1577836800U)) ||
        !text(candidate, "elf_sha256", stage->elf, sizeof(stage->elf)) || !hex(stage->elf, 64) ||
        !text(candidate, "sha256", stage->sha, sizeof(stage->sha)) || !hex(stage->sha, 64) ||
        !text(candidate, "partition_table_sha256", stage->table_sha, sizeof(stage->table_sha)) || !hex(stage->table_sha, 64) ||
        !text(candidate, "bootloader_sha256", stage->bootloader_sha, sizeof(stage->bootloader_sha)) || !hex(stage->bootloader_sha, 64) ||
        !text(candidate, "idf", stage->idf, sizeof(stage->idf)) ||
        !text(contract, "version", stage->version, sizeof(stage->version)) ||
        !number(candidate, "size", OTA_MAX_IMAGE, &stage->size) || stage->size < 288 ||
        !number(candidate, "bootloader_size", 0x8000U, &stage->bootloader_size) || stage->bootloader_size < 24) return false;
    stage->utc_s = utc;
    stage->upload = upload;
    return cJSON_PrintPreallocated((cJSON *)contract, stage->contract, sizeof(stage->contract), false);
}
static void state(const char *value, const char *error)
{
    portENTER_CRITICAL(&s_lock); s_state = value; s_error = error; portEXIT_CRITICAL(&s_lock);
}
static void refresh_owner(void)
{
    /* Caller holds s_lock. A new pairing does not inherit a prior owner's
     * accepted staging session, including when transfer already finished. */
    if (s_work != NULL && !s_busy && strcmp(s_state, "staged") == 0 &&
        s_work->stage.access_revision != monitor_settings_access_revision()) {
        s_state = "failed"; s_error = "pairing_changed";
    }
}
static size_t reply(char *output, size_t capacity, bool accepted, const char *reason)
{
    char logical[33], boot[33], elf[65]; ota_port_identity(logical, boot, elf);
    const unsigned stack_free = ota_port_stack_free();
    ota_boot_status_t boot_status; ota_boot_snapshot(&boot_status);
    portENTER_CRITICAL(&s_lock);
    refresh_owner();
    const int length = snprintf(output, capacity,
        "{\"protocol\":1,\"accepted\":%s,\"reason\":\"%s\",\"logical_id\":\"%s\",\"boot_id\":\"%s\","
        "\"generation\":%" PRIu32 ",\"state\":\"%s\",\"error\":\"%s\",\"request_id\":\"%s\","
        "\"current_elf_sha256\":\"%s\",\"candidate_elf_sha256\":\"%s\",\"received\":%" PRIu32 ","
        "\"size\":%" PRIu32 ",\"target_offset\":%" PRIu32 ",\"worker_stack_free_bytes\":%u,\"activation_supported\":true,"
        "\"boot_state\":\"%s\",\"health_reason\":\"%s\",\"healthy\":%s,\"failed_elf_sha256\":\"%s\"}",
        accepted ? "true" : "false", reason, logical, boot, s_generation, s_state, s_error,
        s_work ? s_work->stage.id : "", elf, s_work ? s_work->stage.elf : "", s_received,
        s_work ? s_work->stage.size : 0, s_work ? s_work->stage.facts.target : 0, stack_free,
        boot_status.state, boot_status.reason, boot_status.healthy ? "true" : "false", boot_status.failed_elf);
    portEXIT_CRITICAL(&s_lock);
    return length > 0 && (size_t)length < capacity ? (size_t)length : 0;
}
size_t monitor_ota_request(unsigned command, const char *input, size_t length,
                           char *output, size_t capacity, uint32_t revision)
{
    if (output == NULL || capacity < 1536) return 0;
    if (revision == 0 || revision != monitor_settings_access_revision()) return reply(output, capacity, false, "pairing_changed");
    if (command == MONITOR_OTA_STATUS && length == 0) return reply(output, capacity, true, "status");
    if (!monitor_ota_mutations_allowed()) return reply(output, capacity, false, "startup_or_activation_pending");
    if (s_work == NULL) return reply(output, capacity, false, "unavailable");
    cJSON *root = parse(input, length);
    if (root == NULL) return reply(output, capacity, false, "invalid_request");
    if (command == MONITOR_OTA_CANCEL || command == MONITOR_OTA_ACTIVATE) {
        static const char *const names[] = {"logical_id", "boot_id", "expected_generation", "request_id", "candidate_elf_sha256"};
        char logical[33], boot[33], elf[65]; ota_port_identity(logical, boot, elf);
        uint32_t generation = 0;
        const cJSON *id = item(root, "request_id"), *identity = item(root, "logical_id"), *session = item(root, "boot_id");
        const bool activate = command == MONITOR_OTA_ACTIVATE;
        const cJSON *candidate = item(root, "candidate_elf_sha256");
        bool valid = keys(root, names, activate ? 5 : 4) && cJSON_IsString(id) && cJSON_IsString(identity) && cJSON_IsString(session) &&
                     strcmp(identity->valuestring, logical) == 0 && strcmp(session->valuestring, boot) == 0 &&
                     number(root, "expected_generation", UINT32_MAX - 1, &generation);
        portENTER_CRITICAL(&s_lock);
        valid = valid && generation == s_generation && strcmp(id->valuestring, s_work->stage.id) == 0;
        if (activate) valid = valid && !s_busy && strcmp(s_state, "staged") == 0 &&
            s_work->stage.access_revision == revision && cJSON_IsString(candidate) &&
            strcmp(candidate->valuestring, s_work->stage.elf) == 0;
        if (valid) {
            ++s_generation;
            if (activate) { s_activating = true; s_busy = true; s_state = "activating"; s_error = "none"; }
            else { s_cancel = true; s_state = s_busy ? "cancelling" : "cancelled"; s_error = "cancelled"; }
        }
        portEXIT_CRITICAL(&s_lock);
        cJSON_Delete(root);
        if (valid && activate) ota_port_wake();
        return reply(output, capacity, valid, valid ? activate ? "activation_queued" : "cancel_requested" : "stale_request");
    }
    stage_t *next = heap_caps_calloc(1, sizeof(*next), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    bool valid = (command == MONITOR_OTA_STAGE || command == MONITOR_OTA_STAGE_UPLOAD) &&
                 next != NULL && stage_parse(root, next, command == MONITOR_OTA_STAGE_UPLOAD);
    cJSON_Delete(root);
    const char *reason = "invalid_request";
    if (valid) {
        next->access_revision = revision;
        if (mbedtls_sha256((const uint8_t *)input, length, next->request_digest, 0) != 0) {
            memset(next, 0, sizeof(*next)); heap_caps_free(next);
            return reply(output, capacity, false, "request_digest_failed");
        }
        char logical[33], boot[33], elf[65]; ota_port_identity(logical, boot, elf);
        valid = strcmp(logical, next->logical) == 0 && strcmp(boot, next->boot) == 0;
        reason = "wrong_target_or_boot";
        if (valid) {
            portENTER_CRITICAL(&s_lock);
            const bool duplicate = strcmp(next->id, s_work->stage.id) == 0;
            const bool same = duplicate && memcmp(next->request_digest, s_work->stage.request_digest, 32) == 0;
            const bool busy = s_busy;
            const bool fresh = next->generation == s_generation;
            portEXIT_CRITICAL(&s_lock);
            if (duplicate || busy || !fresh) {
                memset(next, 0, sizeof(*next)); heap_caps_free(next);
                return reply(output, capacity, same, same ? "existing_request" : busy ? "busy" : "stale_request");
            }
            valid = ota_port_facts(next->bootloader_size, &next->facts) == ESP_OK && next->facts.safe &&
                    next->size <= next->facts.target_size && strcmp(next->table_sha, next->facts.table_sha256) == 0 &&
                    strcmp(next->bootloader_sha, next->facts.bootloader_sha256) == 0;
            reason = "incompatible_target";
            if (valid) {
                portENTER_CRITICAL(&s_lock);
                valid = !s_busy && next->generation == s_generation && revision == monitor_settings_access_revision();
                if (valid) {
                    s_work->stage = *next; ++s_generation; s_received = 0; s_cancel = false; s_busy = true;
                    s_state = "queued"; s_error = "none";
                    s_upload_slot = UPLOAD_EMPTY; s_upload_claimed = s_upload_eof = s_upload_failed = false;
                    s_upload_count = s_upload_offset = s_upload_accepted = 0;
                }
                portEXIT_CRITICAL(&s_lock);
                reason = valid ? "queued" : "stale_request";
                if (valid) ota_port_wake();
            }
        }
    }
    if (next != NULL) { memset(next, 0, sizeof(*next)); heap_caps_free(next); }
    return reply(output, capacity, valid, reason);
}
/* Caller holds the lock. The random request ID binds this single stream to the
 * owner-authorized metadata, boot, and target; a new pairing cannot inherit it. */
static bool upload_matches(const char *id, uint32_t revision)
{
    return s_work != NULL && id != NULL && s_work->stage.upload && !s_activating &&
           revision != 0 && revision == monitor_settings_access_revision() &&
           revision == s_work->stage.access_revision && strcmp(id, s_work->stage.id) == 0;
}
esp_err_t monitor_ota_upload_begin(const char *id, size_t length, uint32_t revision)
{
    portENTER_CRITICAL(&s_lock);
    bool valid = upload_matches(id, revision) && s_busy && !s_cancel && !s_upload_claimed &&
                 length == s_work->stage.size;
    if (valid) s_upload_claimed = true;
    portEXIT_CRITICAL(&s_lock);
    return valid ? ESP_OK : ESP_ERR_INVALID_STATE;
}
esp_err_t monitor_ota_upload_write(const char *id, const uint8_t *bytes, size_t length, uint32_t revision)
{
    if (bytes == NULL || length == 0 || length > MONITOR_OTA_UPLOAD_CHUNK) return ESP_ERR_INVALID_ARG;
    portENTER_CRITICAL(&s_lock);
    bool valid = upload_matches(id, revision) && s_busy && !s_cancel && s_upload_claimed &&
                 !s_upload_failed && !s_upload_eof && length <= s_work->stage.size - s_upload_accepted;
    bool available = s_upload_slot == UPLOAD_EMPTY;
    if (valid && available) s_upload_slot = UPLOAD_WRITING;
    portEXIT_CRITICAL(&s_lock);
    if (!valid) return ESP_ERR_INVALID_STATE;
    if (!available) return ESP_ERR_NOT_FINISHED;
    memcpy(s_work->upload_bytes, bytes, length);
    portENTER_CRITICAL(&s_lock);
    s_upload_count = length; s_upload_offset = 0; s_upload_accepted += length; s_upload_slot = UPLOAD_READY;
    portEXIT_CRITICAL(&s_lock);
    return ESP_OK;
}
esp_err_t monitor_ota_upload_finish(const char *id, uint32_t revision)
{
    portENTER_CRITICAL(&s_lock);
    bool valid = upload_matches(id, revision) && s_upload_claimed && !s_upload_failed && !s_cancel &&
                 s_upload_accepted == s_work->stage.size;
    if (valid) s_upload_eof = true;
    const esp_err_t result = !valid ? ESP_ERR_INVALID_STATE : s_busy ? ESP_ERR_NOT_FINISHED :
                             strcmp(s_state, "staged") == 0 ? ESP_OK : ESP_FAIL;
    portEXIT_CRITICAL(&s_lock);
    return result;
}
void monitor_ota_upload_abort(const char *id, uint32_t revision)
{
    portENTER_CRITICAL(&s_lock);
    if (upload_matches(id, revision) && s_upload_claimed && s_busy) s_upload_failed = true;
    portEXIT_CRITICAL(&s_lock);
}
static bool alive(int64_t deadline)
{
    portENTER_CRITICAL(&s_lock);
    const bool cancel = s_cancel || (s_work->stage.upload && s_upload_failed);
    portEXIT_CRITICAL(&s_lock);
    return !cancel && esp_timer_get_time() < deadline && (s_activating || ota_port_online()) &&
           s_work->stage.access_revision == monitor_settings_access_revision();
}
static int read_source(uint8_t *bytes, size_t capacity, int64_t deadline)
{
    /* IDF's EAGAIN consumed no bytes. Continue the same authenticated stream,
     * checking cancellation/ownership between bounded reads; never reissue GET. */
    while (alive(deadline)) {
        if (s_work->stage.upload) {
            portENTER_CRITICAL(&s_lock);
            const bool failed = s_upload_failed;
            const bool ready = s_upload_slot == UPLOAD_READY;
            const bool eof = s_upload_eof && s_upload_slot == UPLOAD_EMPTY;
            size_t count = ready ? s_upload_count : 0, offset = s_upload_offset;
            if (count > capacity) count = capacity;
            if (ready && !failed) s_upload_slot = UPLOAD_READING;
            portEXIT_CRITICAL(&s_lock);
            if (failed) return -1;
            if (ready) {
                memcpy(bytes, s_work->upload_bytes + offset, count);
                portENTER_CRITICAL(&s_lock);
                s_upload_count -= count; s_upload_offset += count;
                s_upload_slot = s_upload_count ? UPLOAD_READY : UPLOAD_EMPTY;
                portEXIT_CRITICAL(&s_lock);
                return (int)count;
            }
            if (eof) return 0;
            ota_port_yield();
            continue;
        }
        const int count = ota_port_read(bytes, capacity, 4000);
        if (count != OTA_READ_AGAIN) return count;
        ota_port_yield();
    }
    return -1;
}
static bool digest_matches(const uint8_t digest[32], const char *expected)
{
    char actual[65];
    for (size_t i = 0; i < 32; ++i) snprintf(actual + i * 2, 3, "%02x", digest[i]);
    return strcmp(actual, expected) == 0;
}
static bool same_facts(const ota_facts_t *a, const ota_facts_t *b)
{
    return a->safe && b->safe && a->running == b->running && a->target == b->target &&
           a->target_size == b->target_size && strcmp(a->table_sha256, b->table_sha256) == 0 &&
           strcmp(a->bootloader_sha256, b->bootloader_sha256) == 0 &&
           strcmp(a->selection_sha256, b->selection_sha256) == 0;
}
static bool description_matches(const uint8_t *bytes)
{
    const stage_t *stage = &s_work->stage;
    const uint8_t *desc = bytes + 32;
    return bytes[0] == 0xe9 && bytes[12] == 9 && bytes[13] == 0 &&
           memcmp(desc, "\x32\x54\xcd\xab", 4) == 0 &&
           memchr(desc + 16, 0, 32) && strcmp((const char *)desc + 16, stage->version) == 0 &&
           memchr(desc + 48, 0, 32) && strcmp((const char *)desc + 48, "defender_monitor") == 0 &&
           memchr(desc + 112, 0, 32) && strcmp((const char *)desc + 112, stage->idf) == 0 &&
           digest_matches(desc + 144, stage->elf);
}
static bool verify_readback(int64_t deadline)
{
    /* Keep the search marker encoded: another plain marker in this application
     * would violate the release packager's unique embedded-contract check. */
    static const volatile uint8_t marker[] = {30,23,5,25,21,20,14,8,27,25,14,5,12,107,90};
    unsigned matched = 0, found = 0; size_t contract_length = 0;
    bool collecting = false, terminated = false;
    char contract[513] = {0};
    mbedtls_sha256_context hash; mbedtls_sha256_init(&hash);
    bool ok = mbedtls_sha256_starts(&hash, 0) == 0;
    for (size_t offset = 0; ok && offset < s_work->stage.size; ) {
        size_t count = s_work->stage.size - offset;
        if (count > OTA_CHUNK) count = OTA_CHUNK;
        ok = alive(deadline) && ota_port_readback(s_work->stage.facts.target, offset, s_work->bytes, count) == ESP_OK;
        if (!ok) break;
        if (mbedtls_sha256_update(&hash, s_work->bytes, count) != 0) { ok = false; break; }
        for (size_t i = 0; i < count; ++i) {
            uint8_t ch = s_work->bytes[i];
            if (collecting) {
                if (ch == 0) { terminated = true; collecting = false; }
                else if (contract_length < sizeof(contract) - 1) contract[contract_length++] = (char)ch;
                else { ok = false; break; }
            }
            if (ch == (uint8_t)(marker[matched] ^ 90)) ++matched;
            else matched = ch == (uint8_t)(marker[0] ^ 90) ? 1 : 0;
            if (matched == sizeof(marker)) { ++found; matched = 0; if (found == 1) collecting = true; }
        }
        offset += count; ota_port_yield();
    }
    uint8_t digest[32];
    if (mbedtls_sha256_finish(&hash, digest) != 0) ok = false;
    mbedtls_sha256_free(&hash);
    cJSON *actual = parse(contract, contract_length), *expected = parse(s_work->stage.contract, strlen(s_work->stage.contract));
    ok = ok && found == 1 && terminated && digest_matches(digest, s_work->stage.sha) &&
         actual != NULL && expected != NULL && cJSON_Compare(actual, expected, true);
    cJSON_Delete(actual); cJSON_Delete(expected); return ok;
}
void monitor_ota_step(void)
{
    monitor_ota_worker_progress();
    portENTER_CRITICAL(&s_lock);
    const bool activate = s_busy && s_activating && strcmp(s_state, "activating") == 0;
    const bool queued = s_busy && (strcmp(s_state, "queued") == 0 || strcmp(s_state, "cancelling") == 0);
    portEXIT_CRITICAL(&s_lock);
    if (activate) {
        const int64_t deadline = esp_timer_get_time() + OTA_DEADLINE_US;
        ota_facts_t facts;
        const stage_t *stage = &s_work->stage;
        bool ok = alive(deadline) && ota_boot_ready() &&
            ota_port_facts(stage->bootloader_size, &facts) == ESP_OK && same_facts(&facts, &stage->facts) &&
            ota_port_readback(stage->facts.target, 0, s_work->bytes, 288) == ESP_OK && description_matches(s_work->bytes) &&
            verify_readback(deadline) && alive(deadline) &&
            ota_port_facts(stage->bootloader_size, &facts) == ESP_OK && same_facts(&facts, &stage->facts);
        if (ok) ok = ota_port_select(stage->facts.target) == ESP_OK;
        if (ok) { state("restarting", "none"); ota_port_restart(); }
        else {
            portENTER_CRITICAL(&s_lock);
            s_state = "failed"; s_error = "activation_verification_or_selection"; s_busy = false; s_activating = false;
            portEXIT_CRITICAL(&s_lock);
        }
        return;
    }
    if (!queued) return;
    const int64_t deadline = esp_timer_get_time() + OTA_DEADLINE_US;
    stage_t *stage = &s_work->stage;
    const char *failure = "cancelled_or_disconnected";
    bool writer = false, ok = alive(deadline);
    ota_facts_t facts;
    if (ok) {
        ok = ota_port_facts(stage->bootloader_size, &facts) == ESP_OK && same_facts(&facts, &stage->facts);
        failure = "target_changed";
    }
    char server_name[64]; snprintf(server_name, sizeof(server_name), "update-%s.local", stage->id);
    if (ok && !stage->upload) { state("connecting", "none"); ok = ota_port_open(stage->url, stage->certificate, server_name,
        stage->token, stage->utc_s, stage->size) == ESP_OK; failure = "source_tls_or_http"; }
    size_t first = 0;
    if (ok) failure = "candidate_header_read";
    while (ok && first < 288) {
        ok = alive(deadline);
        if (!ok) break;
        int count = read_source(s_work->bytes + first, OTA_CHUNK - first, deadline);
        ok = count > 0 && (size_t)count <= OTA_CHUNK - first && first + (size_t)count <= stage->size;
        if (ok) first += (size_t)count;
    }
    if (ok) { ok = description_matches(s_work->bytes); failure = "candidate_identity"; }
    if (ok) { ok = alive(deadline) && ota_port_begin(stage->facts.target) == ESP_OK; writer = ok; failure = "flash_begin"; }
    mbedtls_sha256_context hash; mbedtls_sha256_init(&hash);
    if (mbedtls_sha256_starts(&hash, 0) != 0) { ok = false; failure = "sha256_failed"; }
    size_t count = first;
    while (ok) {
        state("downloading", "none");
        ok = alive(deadline) && ota_port_write(s_work->bytes, count) == ESP_OK;
        failure = "transfer_or_write";
        if (!ok) break;
        if (mbedtls_sha256_update(&hash, s_work->bytes, count) != 0) { ok = false; failure = "sha256_failed"; break; }
        portENTER_CRITICAL(&s_lock); s_received += (uint32_t)count; const size_t received = s_received; portEXIT_CRITICAL(&s_lock);
        ota_port_yield();
        if (received == stage->size) break;
        const size_t remaining = stage->size - received;
        int got = read_source(s_work->bytes, remaining < OTA_CHUNK ? remaining : OTA_CHUNK, deadline);
        ok = got > 0 && (size_t)got <= remaining && (size_t)got <= OTA_CHUNK;
        count = ok ? (size_t)got : 0;
    }
    uint8_t digest[32];
    if (mbedtls_sha256_finish(&hash, digest) != 0) { ok = false; failure = "sha256_failed"; }
    mbedtls_sha256_free(&hash);
    if (ok) { ok = alive(deadline) && read_source(s_work->bytes, 1, deadline) == 0 && digest_matches(digest, stage->sha); failure = "image_length_or_digest"; }
    if (ok) { state("verifying", "none"); ok = ota_port_finish() == ESP_OK; writer = false; failure = "native_image_validation"; }
    if (ok) { ok = verify_readback(deadline); failure = "flash_or_contract_verification"; }
    if (ok) { ok = alive(deadline) && ota_port_facts(stage->bootloader_size, &facts) == ESP_OK &&
        same_facts(&facts, &stage->facts); failure = "target_changed"; }
    if (writer) ota_port_abort();
    ota_port_close();
    /* The busy owner still excludes another stage while credentials are cleared.
     * Do not clear the transfer buffer with interrupts masked. */
    memset(stage->token, 0, sizeof(stage->token)); memset(stage->certificate, 0, sizeof(stage->certificate));
    memset(stage->url, 0, sizeof(stage->url)); memset(s_work->bytes, 0, sizeof(s_work->bytes));
    portENTER_CRITICAL(&s_lock);
    if (ok && (stage->access_revision != monitor_settings_access_revision() || esp_timer_get_time() >= deadline)) {
        ok = false; failure = "pairing_changed_or_deadline";
    }
    s_state = s_cancel ? "cancelled" : ok ? "staged" : "failed";
    s_error = s_cancel ? "cancelled" : ok ? "none" : failure;
    s_busy = false;
    portEXIT_CRITICAL(&s_lock);
}
esp_err_t monitor_ota_init(void)
{
    if (s_work != NULL) return ESP_ERR_INVALID_STATE;
    s_work = heap_caps_calloc(1, sizeof(*s_work), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_work == NULL) { state("unavailable", "allocation_failed"); return ESP_ERR_NO_MEM; }
    esp_err_t error = ota_port_start();
    if (error != ESP_OK) {
        heap_caps_free(s_work); s_work = NULL; state("unavailable", "worker_start_failed"); return error;
    }
    state("idle", "none"); return ESP_OK;
}
bool monitor_ota_display(char title[25], char detail[25])
{
    char logical[33], boot[33], elf[65]; ota_port_identity(logical, boot, elf);
    ota_boot_status_t boot_status; ota_boot_snapshot(&boot_status);
    portENTER_CRITICAL(&s_lock);
    refresh_owner();
    const bool boot_page = strcmp(s_state, "idle") == 0 || s_work == NULL;
    const bool show = (esp_timer_get_time() / INT64_C(2000000)) % 2 == 0;
    if (show) {
        snprintf(title, 25, "OTA %.18s", boot_page ? boot_status.state : s_state);
        for (char *p = title; *p; ++p) {
            if (*p >= 'a' && *p <= 'z') *p -= 'a' - 'A';
            else if (*p == '_') *p = ' ';
        }
        if (boot_page) {
            snprintf(detail, 25, "%.6s %.16s", elf, boot_status.healthy ? "LOCAL HEALTH OK" : boot_status.reason);
        } else if (strcmp(s_state, "failed") == 0) {
            snprintf(detail, 25, "%.24s", s_error);
            for (char *p = detail; *p; ++p) if (*p == '_') *p = ' ';
        } else snprintf(detail, 25, "%u%% %.6s>%.6s",
            s_work->stage.size ? (unsigned)(100ULL * s_received / s_work->stage.size) : 0, elf, s_work->stage.elf);
        for (char *p = detail; *p; ++p) {
            if (*p >= 'a' && *p <= 'z') *p -= 'a' - 'A';
            else if (*p == '_') *p = ' ';
        }
    }
    portEXIT_CRITICAL(&s_lock); return show;
}
