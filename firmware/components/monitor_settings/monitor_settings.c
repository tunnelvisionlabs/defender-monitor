#include "monitor_settings.h"
#include "settings_crypto.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_random.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define PROFILE "xiao-esp32s3-sense-ov3660-round-display"
#define MAX_REVISION 2147483646
static const char *const keys[] = {"wifi", "broker", "pairing"};
static cJSON *s_records[3];
static esp_err_t s_errors[3], s_id_error, s_cfg_error;
static char s_id[33], s_fingerprint[65];
static bool s_initialized;
static portMUX_TYPE s_wifi_lock = portMUX_INITIALIZER_UNLOCKED;
static monitor_wifi_settings_t s_wifi;
static monitor_inspection_access_t s_access;
static SemaphoreHandle_t s_access_mutex;
static uint32_t s_access_revision;
static char s_public_id[33];

static void publish_access(void)
{
    portENTER_CRITICAL(&s_wifi_lock);
    s_access_revision = s_records[2] == NULL ? 0 :
        (uint32_t)cJSON_GetObjectItemCaseSensitive(s_records[2], "revision")->valueint;
    memcpy(s_public_id, s_id, sizeof(s_id));
    portEXIT_CRITICAL(&s_wifi_lock);
    if (s_access_mutex == NULL) return;
    if (xSemaphoreTake(s_access_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return;
    memset(&s_access, 0, sizeof(s_access));
    s_access.error = s_errors[2];
    memcpy(s_access.logical_id, s_id, sizeof(s_id));
    if (s_records[2] != NULL) {
        s_access.revision = (uint32_t)cJSON_GetObjectItemCaseSensitive(s_records[2], "revision")->valueint;
        const cJSON *value = cJSON_GetObjectItemCaseSensitive(s_records[2], "value");
        strcpy(s_access.server_name, cJSON_GetObjectItemCaseSensitive(value, "server_name")->valuestring);
        strcpy(s_access.certificate, cJSON_GetObjectItemCaseSensitive(value, "certificate")->valuestring);
        strcpy(s_access.private_key, cJSON_GetObjectItemCaseSensitive(value, "private_key")->valuestring);
        strcpy(s_access.access_token, cJSON_GetObjectItemCaseSensitive(value, "access_token")->valuestring);
    }
    xSemaphoreGive(s_access_mutex);
}

esp_err_t monitor_settings_get_access(monitor_inspection_access_t *output)
{
    if (output == NULL) return ESP_ERR_INVALID_ARG;
    if (s_access_mutex == NULL) return ESP_ERR_NO_MEM;
    if (xSemaphoreTake(s_access_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    *output = s_access;
    xSemaphoreGive(s_access_mutex);
    return output->revision == monitor_settings_access_revision() ? ESP_OK : ESP_ERR_INVALID_STATE;
}

uint32_t monitor_settings_access_revision(void)
{
    portENTER_CRITICAL(&s_wifi_lock);
    const uint32_t revision = s_access_revision;
    portEXIT_CRITICAL(&s_wifi_lock);
    return revision;
}

void monitor_settings_get_identity(char output[33])
{
    portENTER_CRITICAL(&s_wifi_lock);
    memcpy(output, s_public_id, sizeof(s_public_id));
    portEXIT_CRITICAL(&s_wifi_lock);
}

static void publish_wifi(void)
{
    monitor_wifi_settings_t next = {0};
    next.valid = s_id_error == ESP_OK || (s_id_error == ESP_ERR_NVS_NOT_FOUND && s_records[0] == NULL);
    next.valid = next.valid && (s_records[0] != NULL || s_errors[0] == ESP_ERR_NVS_NOT_FOUND);
    if (s_records[0] != NULL) {
        next.revision = (uint32_t)cJSON_GetObjectItemCaseSensitive(s_records[0], "revision")->valueint;
        const cJSON *value = cJSON_GetObjectItemCaseSensitive(s_records[0], "value");
        next.configured = !cJSON_IsNull(value);
        if (next.configured) {
            strcpy(next.ssid, cJSON_GetObjectItemCaseSensitive(value, "ssid")->valuestring);
            strcpy(next.password, cJSON_GetObjectItemCaseSensitive(value, "password")->valuestring);
        }
    }
    portENTER_CRITICAL(&s_wifi_lock);
    s_wifi = next;
    portEXIT_CRITICAL(&s_wifi_lock);
}

void monitor_settings_get_wifi(monitor_wifi_settings_t *output)
{
    if (output == NULL) return;
    portENTER_CRITICAL(&s_wifi_lock);
    *output = s_wifi;
    portEXIT_CRITICAL(&s_wifi_lock);
}

static bool hex_string(const char *text, size_t length)
{
    if (text == NULL || strlen(text) != length) return false;
    for (size_t i = 0; i < length; ++i) {
        if (!((text[i] >= '0' && text[i] <= '9') || (text[i] >= 'a' && text[i] <= 'f'))) return false;
    }
    return true;
}

static bool fields(const cJSON *object, const char *const *names, size_t count)
{
    if (!cJSON_IsObject(object) || (size_t)cJSON_GetArraySize(object) != count) return false;
    for (size_t i = 0; i < count; ++i) {
        unsigned found = 0;
        for (const cJSON *item = object->child; item != NULL; item = item->next) {
            if (item->string != NULL && strcmp(item->string, names[i]) == 0) ++found;
        }
        if (found != 1) return false;
    }
    return true;
}

static const char *text(const cJSON *object, const char *key, size_t minimum, size_t maximum)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);
    if (!cJSON_IsString(item) || item->valuestring == NULL) return NULL;
    const size_t length = strlen(item->valuestring);
    if (length < minimum || length > maximum) return NULL;
    return item->valuestring;
}

static bool integer(const cJSON *object, const char *key, int minimum, int maximum)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);
    return cJSON_IsNumber(item) && item->valuedouble == item->valueint &&
           item->valueint >= minimum && item->valueint <= maximum;
}

static bool wifi_valid(const cJSON *value)
{
    static const char *const names[] = {"ssid", "password"};
    if (cJSON_IsNull(value)) return true;
    if (!fields(value, names, 2) || text(value, "ssid", 1, 32) == NULL) return false;
    const char *password = text(value, "password", 8, 64);
    if (password == NULL) return false;
    if (strlen(password) == 64) return hex_string(password, 64);
    for (const char *p = password; *p != '\0'; ++p) if (*p < 32 || *p > 126) return false;
    return true;
}

static bool broker_valid(const cJSON *value)
{
    static const char *const names[] = {"host", "port", "transport", "username", "password", "ca"};
    if (cJSON_IsNull(value)) return true;
    if (!fields(value, names, 6) || !integer(value, "port", 1, 65535) ||
        text(value, "username", 0, 128) == NULL || text(value, "password", 0, 256) == NULL) return false;
    const char *host = text(value, "host", 1, 253);
    const char *transport = text(value, "transport", 3, 5);
    const char *ca = text(value, "ca", 0, 4096);
    if (host == NULL || transport == NULL || ca == NULL) return false;
    size_t label = 0;
    for (const char *p = host; *p != '\0'; ++p) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '-' || *p == '.')) return false;
        if (*p == '.') {
            if (label == 0 || p[-1] == '-') return false;
            label = 0;
        } else {
            if ((label == 0 && *p == '-') || ++label > 63) return false;
        }
    }
    if (label == 0 || host[strlen(host) - 1] == '-') return false;
    if (strcmp(transport, "tls") == 0) return settings_ca(ca);
    /* Plaintext requires the explicit transport name, never a TLS fallback. */
    return strcmp(transport, "plain") == 0 && *ca == '\0';
}

static bool pairing_valid(const cJSON *value, char fingerprint[65])
{
    static const char *const names[] = {"logical_id", "profile", "server_name", "certificate", "private_key", "access_token"};
    if (!fields(value, names, 6)) return false;
    const char *id = text(value, "logical_id", 32, 32);
    const char *profile = text(value, "profile", 1, 64);
    const char *name = text(value, "server_name", 1, 64);
    const char *cert = text(value, "certificate", 1, 2048);
    const char *key = text(value, "private_key", 1, 1024);
    const char *token = text(value, "access_token", 64, 64);
    char expected[64];
    snprintf(expected, sizeof(expected), "defender-%s.local", s_id);
    return id != NULL && strcmp(id, s_id) == 0 && profile != NULL && strcmp(profile, PROFILE) == 0 &&
           name != NULL && strcmp(name, expected) == 0 && cert != NULL && key != NULL &&
           hex_string(token, 64) && settings_certificate(cert, key, name, fingerprint);
}

static bool record_valid(unsigned index, const cJSON *record, char fingerprint[65])
{
    static const char *const names[] = {"version", "revision", "value"};
    if (!fields(record, names, 3) || !integer(record, "version", 1, 1) ||
        !integer(record, "revision", 1, MAX_REVISION)) return false;
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
    return index == 0 ? wifi_valid(value) : index == 1 ? broker_valid(value) : pairing_valid(value, fingerprint);
}

static cJSON *parse(const char *json, size_t length)
{
    if (json == NULL || length == 0 || length > MONITOR_SETTINGS_MAX || memchr(json, 0, length) != NULL) return NULL;
    unsigned depth = 0;
    bool quoted = false, escaped = false;
    for (size_t i = 0; i < length; ++i) {
        if (quoted) {
            if (escaped) escaped = false;
            else if (json[i] == '\\') escaped = true;
            else if (json[i] == '"') quoted = false;
        } else if (json[i] == '"') quoted = true;
        else if (json[i] == '{' || json[i] == '[') { if (++depth > 8) return NULL; }
        else if (json[i] == '}' || json[i] == ']') { if (depth == 0) return NULL; --depth; }
    }
    if (depth != 0 || quoted) return NULL;
    /* cJSON decodes escaped NULs into C strings. Reject them before decoding. */
    for (size_t i = 0; i + 5 < length; ++i) {
        if (json[i] == '\\' && memcmp(json + i, "\\u0000", 6) == 0) return NULL;
    }
    const char *end = NULL;
    cJSON *result = cJSON_ParseWithLengthOpts(json, length, &end, false);
    if (result == NULL) return NULL;
    while (end < json + length && (*end == ' ' || *end == '\r' || *end == '\n' || *end == '\t')) ++end;
    if (end != json + length) { cJSON_Delete(result); return NULL; }
    return result;
}

static esp_err_t read_blob(const char *partition, const char *key, char **output, size_t *length)
{
    nvs_handle_t handle;
    esp_err_t error = nvs_open_from_partition(partition, "monitor", NVS_READONLY, &handle);
    if (error != ESP_OK) return error;
    error = nvs_get_blob(handle, key, NULL, length);
    if (error == ESP_OK && (*length == 0 || *length > MONITOR_SETTINGS_MAX)) error = ESP_ERR_INVALID_SIZE;
    if (error == ESP_OK) {
        *output = calloc(*length + 1, 1);
        if (*output == NULL) error = ESP_ERR_NO_MEM;
        else error = nvs_get_blob(handle, key, *output, length);
    }
    nvs_close(handle);
    return error;
}

static esp_err_t write_blob(const char *partition, const char *key, const char *bytes, size_t length)
{
    nvs_handle_t handle;
    esp_err_t error = nvs_open_from_partition(partition, "monitor", NVS_READWRITE, &handle);
    if (error != ESP_OK) return error;
    error = nvs_set_blob(handle, key, bytes, length);
    if (error == ESP_OK) error = nvs_commit(handle);
    nvs_close(handle);
    if (error == ESP_OK) {
        char *check = NULL;
        size_t size = 0;
        error = read_blob(partition, key, &check, &size);
        if (error == ESP_OK && (size != length || memcmp(check, bytes, length) != 0)) error = ESP_ERR_INVALID_RESPONSE;
        if (check != NULL) { memset(check, 0, size); free(check); }
    }
    return error;
}

void monitor_settings_init(void)
{
    if (s_initialized) return;
    s_initialized = true;
    s_access_mutex = xSemaphoreCreateMutex();
    s_id_error = nvs_flash_init_partition("monitor_id");
    s_cfg_error = nvs_flash_init_partition("monitor_cfg");
    char *bytes = NULL;
    size_t size = 0;
    if (s_id_error == ESP_OK) {
        s_id_error = read_blob("monitor_id", "identity", &bytes, &size);
        if (s_id_error == ESP_OK) {
            if (size != 35 || memcmp(bytes, "v1:", 3) != 0 || !hex_string(bytes + 3, 32)) s_id_error = ESP_ERR_INVALID_RESPONSE;
            else memcpy(s_id, bytes + 3, 33);
        }
        free(bytes);
    }
    for (unsigned i = 0; i < 3; ++i) {
        bytes = NULL;
        size = 0;
        s_errors[i] = s_cfg_error;
        if (s_errors[i] == ESP_OK) s_errors[i] = read_blob("monitor_cfg", keys[i], &bytes, &size);
        if (s_errors[i] == ESP_OK) {
            s_records[i] = parse(bytes, size);
            if (!record_valid(i, s_records[i], s_fingerprint)) {
                cJSON_Delete(s_records[i]);
                s_records[i] = NULL;
                s_errors[i] = ESP_ERR_INVALID_RESPONSE;
            }
        }
        if (bytes != NULL) { memset(bytes, 0, size); free(bytes); }
    }
    publish_wifi();
    publish_access();
}

esp_err_t monitor_settings_bootstrap(void)
{
    if (!s_initialized) return ESP_ERR_INVALID_STATE;
    if (s_id_error == ESP_OK) return ESP_OK;
    if (s_id_error != ESP_ERR_NVS_NOT_FOUND) return s_id_error;
    uint8_t random[16];
    char record[36] = "v1:";
    esp_fill_random(random, sizeof(random));
    for (size_t i = 0; i < sizeof(random); ++i) snprintf(record + 3 + 2 * i, 3, "%02x", random[i]);
    const esp_err_t error = write_blob("monitor_id", "identity", record, 35);
    if (error == ESP_OK) { memcpy(s_id, record + 3, 33); s_id_error = ESP_OK; publish_wifi(); publish_access(); }
    /* A failed save may have reached flash; never generate another ID this boot. */
    else s_id_error = error;
    return error;
}

bool monitor_settings_boot_ready(void)
{
    if (!s_initialized || s_access_mutex == NULL || s_cfg_error != ESP_OK ||
        (s_id_error != ESP_OK && s_id_error != ESP_ERR_NVS_NOT_FOUND)) return false;
    for (unsigned i = 0; i < 3; ++i)
        if (s_errors[i] != ESP_OK && s_errors[i] != ESP_ERR_NVS_NOT_FOUND) return false;
    return true;
}

static int revision(unsigned index)
{
    return s_records[index] == NULL ? 0 : cJSON_GetObjectItemCaseSensitive(s_records[index], "revision")->valueint;
}

size_t monitor_settings_save(unsigned kind, const char *json, size_t length, char *result, size_t capacity)
{
    bool accepted = false, saved = false;
    esp_err_t error = ESP_ERR_INVALID_ARG;
    int current = 0;
    cJSON *input = parse(json, length), *record = NULL;
    char fingerprint[65] = {0};
    static const char *const names[] = {"version", "expected_revision", "value"};
    if (s_initialized && kind >= 1 && kind <= 3) {
        const unsigned index = kind - 1;
        current = revision(index);
        if (s_id_error != ESP_OK) error = s_id_error;
        else if (s_errors[index] != ESP_OK && s_errors[index] != ESP_ERR_NVS_NOT_FOUND) error = s_errors[index];
        else if (fields(input, names, 3) && integer(input, "version", 1, 1) &&
                 integer(input, "expected_revision", current, current) && current < MAX_REVISION) {
            record = cJSON_Duplicate(input, true);
            if (record != NULL) {
                cJSON_DeleteItemFromObjectCaseSensitive(record, "expected_revision");
                cJSON_AddNumberToObject(record, "revision", current + 1);
            }
            if (record_valid(index, record, fingerprint)) {
                accepted = true;
                char *encoded = cJSON_PrintUnformatted(record);
                error = encoded == NULL ? ESP_ERR_NO_MEM : write_blob("monitor_cfg", keys[index], encoded, strlen(encoded));
                if (encoded != NULL) { memset(encoded, 0, strlen(encoded)); free(encoded); }
                if (error == ESP_OK) {
                    cJSON_Delete(s_records[index]);
                    s_records[index] = record;
                    record = NULL;
                    s_errors[index] = ESP_OK;
                    if (index == 2) memcpy(s_fingerprint, fingerprint, sizeof(s_fingerprint));
                    saved = true;
                    ++current;
                    if (index == 0) publish_wifi();
                    if (index == 2) publish_access();
                } else {
                    /* Preserve the last confirmed in-memory record, block further
                     * writes until reboot/readback resolves an uncertain commit. */
                    s_errors[index] = error;
                }
            }
        }
    }
    cJSON_Delete(record);
    cJSON_Delete(input);
    const int count = snprintf(result, capacity,
        "{\"accepted\":%s,\"saved\":%s,\"applied\":false,\"revision\":%d,\"error\":%d}",
        accepted ? "true" : "false", saved ? "true" : "false", current, error);
    return count > 0 && (size_t)count < capacity ? (size_t)count : 0;
}

size_t monitor_settings_status(char *output, size_t capacity)
{
    const cJSON *pair = s_records[2] == NULL ? NULL : cJSON_GetObjectItemCaseSensitive(s_records[2], "value");
    const char *name = pair == NULL ? "" : text(pair, "server_name", 1, 64);
    const bool wifi = s_records[0] != NULL && !cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(s_records[0], "value"));
    const bool broker = s_records[1] != NULL && !cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(s_records[1], "value"));
    const int count = snprintf(output, capacity,
        "{\"version\":1,\"logical_id\":\"%s\",\"identity_error\":%d,"
        "\"wifi\":{\"configured\":%s,\"revision\":%d,\"error\":%d},"
        "\"broker\":{\"configured\":%s,\"revision\":%d,\"error\":%d},"
        "\"pairing\":{\"configured\":%s,\"revision\":%d,\"error\":%d,\"server_name\":\"%s\",\"certificate_sha256\":\"%s\"},"
        "\"application\":\"see_network_status\"}", s_id, s_id_error,
        wifi ? "true" : "false", revision(0), s_errors[0],
        broker ? "true" : "false", revision(1), s_errors[1],
        pair == NULL ? "false" : "true", revision(2), s_errors[2], name, s_fingerprint);
    return count > 0 && (size_t)count < capacity ? (size_t)count : 0;
}
