/* Bench-only valid application: no monitor console or peripheral startup.
 * Keep this separate from production, and install only its application image.
 * It never opens persistent storage or changes USB/board GPIO configuration.
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

void app_main(void)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
