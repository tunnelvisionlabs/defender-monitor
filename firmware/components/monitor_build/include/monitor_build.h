#pragma once

/**
 * Immutable JSON release contract, valid for the application's lifetime.
 * Callable from task context without blocking, allocation, or device access.
 * Describes the selected build profile, not independently detected board identity.
 * storage_abi versions the reserved storage arrangement; record schemas are
 * introduced by their owners. Does not imply implemented OTA or saved settings.
 */
const char *monitor_build_contract(void);

/** Write the exact SDK application ELF SHA-256 as 64 lowercase hex characters
 * and a terminator. Caller provides 65 bytes; NULL is ignored. No allocation.
 */
void monitor_build_elf_sha256(char output[65]);
