#pragma once
#include <stdbool.h>

/* SDK cryptographic boundary: PEM syntax/trust, key match, and certificate DNS
 * identity. Provisioning permits certificate time flags because device time is
 * unset; the future Windows TLS client must check time and hostname normally.
 * fingerprint is SHA-256 of public certificate DER, never private record bytes.
 */
bool settings_certificate(const char *certificate, const char *private_key,
                           const char *server_name, char fingerprint[65]);
bool settings_ca(const char *certificate);
