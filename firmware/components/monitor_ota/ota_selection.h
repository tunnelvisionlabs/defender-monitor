#pragma once
#include <stdbool.h>
#include "esp_flash_partitions.h"

/* Bind a stable SDK metadata snapshot to its effective selection. active is
 * the SDK-selected record index (0/1), or -1 for a separately verified erased
 * initial partition. The caller validates selection/state and snapshot stability.
 * No input is retained or changed; hashing is synchronous with a fixed-size context.
 * On failure output is empty. Inactive-record cleanup does not alter the guard. */
bool ota_selection_fingerprint(const esp_ota_select_entry_t entries[2], int active, char output[65]);
