#pragma once
#include <stddef.h>
#include "esp_err.h"
/* Start the bounded network lifecycle owner after USB/common inspection init.
 * Server task/session work never runs on the camera or Wi-Fi controller task.
 */
esp_err_t inspect_https_init(void);
size_t inspect_https_status(char *output, size_t capacity);
