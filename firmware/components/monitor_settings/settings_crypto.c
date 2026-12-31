#include "settings_crypto.h"
#include <stdio.h>
#include <string.h>
#include "esp_random.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "mbedtls/x509_crt.h"

static int random_bytes(void *context, unsigned char *output, size_t length)
{
    (void)context;
    esp_fill_random(output, length);
    return 0;
}

bool settings_ca(const char *certificate)
{
    mbedtls_x509_crt cert;
    mbedtls_x509_crt_init(&cert);
    const bool valid = mbedtls_x509_crt_parse(&cert, (const unsigned char *)certificate,
                                              strlen(certificate) + 1) == 0 && cert.MBEDTLS_PRIVATE(ca_istrue);
    mbedtls_x509_crt_free(&cert);
    return valid;
}

bool settings_certificate(const char *certificate, const char *private_key,
                           const char *server_name, char fingerprint[65])
{
    mbedtls_x509_crt cert;
    mbedtls_pk_context key;
    mbedtls_x509_crt_init(&cert);
    mbedtls_pk_init(&key);
    uint32_t flags = 0;
    bool valid = mbedtls_x509_crt_parse(&cert, (const unsigned char *)certificate,
                                         strlen(certificate) + 1) == 0 && cert.next == NULL &&
                 mbedtls_pk_parse_key(&key, (const unsigned char *)private_key,
                                      strlen(private_key) + 1, NULL, 0, random_bytes, NULL) == 0;
    if (valid) {
        (void)mbedtls_x509_crt_verify(&cert, &cert, NULL, server_name, &flags, NULL, NULL);
        valid = cert.MBEDTLS_PRIVATE(ca_istrue) &&
                (flags & ~(MBEDTLS_X509_BADCERT_EXPIRED | MBEDTLS_X509_BADCERT_FUTURE)) == 0 &&
                mbedtls_pk_get_type(&key) == MBEDTLS_PK_ECKEY &&
                mbedtls_pk_get_bitlen(&key) == 256 &&
                mbedtls_pk_check_pair(&cert.pk, &key, random_bytes, NULL) == 0;
    }
    if (valid) {
        unsigned char hash[32];
        valid = mbedtls_sha256(cert.raw.p, cert.raw.len, hash, 0) == 0;
        if (valid) for (size_t i = 0; i < sizeof(hash); ++i) snprintf(fingerprint + 2 * i, 3, "%02x", hash[i]);
    }
    mbedtls_pk_free(&key);
    mbedtls_x509_crt_free(&cert);
    return valid;
}
