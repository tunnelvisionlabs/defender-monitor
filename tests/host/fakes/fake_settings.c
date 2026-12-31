#include "fake_settings.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

esp_err_t fake_settings_init_error, fake_settings_write_error, fake_settings_commit_error;
unsigned fake_settings_writes;
typedef struct { char partition[16], key[16], value[8193]; size_t length; } entry_t;
static entry_t entries[8], pending;
static const char *const partitions[] = {"monitor_id", "monitor_cfg"};
static entry_t *find(const char *partition, const char *key)
{
    for (size_t i = 0; i < 8; ++i) {
        if (strcmp(entries[i].partition, partition) == 0 && strcmp(entries[i].key, key) == 0) return &entries[i];
    }
    return NULL;
}
void fake_settings_seed(const char *partition, const char *key, const char *value)
{
    entry_t *entry = find(partition, key);
    if (entry == NULL) for (size_t i = 0; i < 8; ++i) if (entries[i].length == 0) { entry = &entries[i]; break; }
    assert(entry != NULL && strlen(value) < sizeof(entry->value));
    strcpy(entry->partition, partition);
    strcpy(entry->key, key);
    strcpy(entry->value, value);
    entry->length = strlen(value);
}
const char *fake_settings_stored(const char *partition, const char *key)
{
    entry_t *entry = find(partition, key);
    return entry == NULL ? NULL : entry->value;
}
esp_err_t nvs_flash_init_partition(const char *partition)
{
    assert(strcmp(partition, "monitor_id") == 0 || strcmp(partition, "monitor_cfg") == 0);
    return fake_settings_init_error;
}
esp_err_t nvs_open_from_partition(const char *partition, const char *space, nvs_open_mode_t mode, nvs_handle_t *handle)
{
    assert(strcmp(space, "monitor") == 0);
    for (unsigned i = 0; i < 2; ++i) if (strcmp(partition, partitions[i]) == 0) {
        *handle = i + 1;
        if (mode == NVS_READONLY) {
            bool found = false;
            for (size_t j = 0; j < 8; ++j) if (strcmp(entries[j].partition, partition) == 0) found = true;
            if (!found) return ESP_ERR_NVS_NOT_FOUND;
        }
        return ESP_OK;
    }
    abort(); /* Calibration, system NVS, and all other partitions are forbidden. */
}
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *value, size_t *length)
{
    assert(handle >= 1 && handle <= 2);
    entry_t *entry = find(partitions[handle - 1], key);
    if (entry == NULL) return ESP_ERR_NVS_NOT_FOUND;
    if (value != NULL) {
        if (*length < entry->length) return ESP_ERR_NVS_INVALID_LENGTH;
        memcpy(value, entry->value, entry->length);
    }
    *length = entry->length;
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value, size_t length)
{
    assert(handle >= 1 && handle <= 2 && length <= 8192);
    ++fake_settings_writes;
    if (fake_settings_write_error != ESP_OK) return fake_settings_write_error;
    strcpy(pending.partition, partitions[handle - 1]);
    strcpy(pending.key, key);
    memcpy(pending.value, value, length);
    pending.value[length] = '\0';
    pending.length = length;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t handle)
{
    (void)handle;
    if (fake_settings_commit_error != ESP_OK) return fake_settings_commit_error;
    assert(pending.length != 0);
    fake_settings_seed(pending.partition, pending.key, pending.value);
    memset(&pending, 0, sizeof(pending));
    return ESP_OK;
}
void nvs_close(nvs_handle_t handle)
{
    (void)handle;
    memset(&pending, 0, sizeof(pending));
}
void esp_fill_random(void *output, size_t length)
{
    /* Deterministic SDK-boundary entropy for fictional tests only. */
    for (size_t i = 0; i < length; ++i) ((unsigned char *)output)[i] = (unsigned char)(i + 1);
}
void fake_enter_critical(portMUX_TYPE *lock) { (void)lock; }
void fake_exit_critical(portMUX_TYPE *lock) { (void)lock; }
static int mutex_taken;
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &mutex_taken; }
int xSemaphoreTake(SemaphoreHandle_t handle, unsigned ticks)
{
    (void)ticks;
    int *taken = handle;
    if (*taken) return 0;
    *taken = 1;
    return pdTRUE;
}
int xSemaphoreGive(SemaphoreHandle_t handle) { *(int *)handle = 0; return pdTRUE; }
