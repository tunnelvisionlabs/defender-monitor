#pragma once
#include <stddef.h>
#include "esp_err.h"
extern esp_err_t fake_settings_init_error, fake_settings_write_error, fake_settings_commit_error;
extern unsigned fake_settings_writes;
void fake_settings_seed(const char *partition, const char *key, const char *value);
const char *fake_settings_stored(const char *partition, const char *key);
