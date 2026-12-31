#include "monitor_build.h"

#include <stddef.h>
#include "esp_app_desc.h"
#include "monitor_build_config.h"

/* The packager reads this same contract from the linked application image. */
static const char s_contract[] = "DM_CONTRACT_V1\0" MONITOR_BUILD_JSON;

const char *monitor_build_contract(void)
{
    return s_contract + sizeof("DM_CONTRACT_V1");
}

void monitor_build_elf_sha256(char output[65])
{
    if (output == NULL) return;
    static const char hex[] = "0123456789abcdef";
    const esp_app_desc_t *app = esp_app_get_description();
    for (size_t i = 0; i < 32; ++i) {
        output[2 * i] = hex[app->app_elf_sha256[i] >> 4];
        output[2 * i + 1] = hex[app->app_elf_sha256[i] & 15];
    }
    output[64] = '\0';
}
