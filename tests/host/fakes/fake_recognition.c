#include "fake_recognition.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include <assert.h>
#include <stdlib.h>

int64_t fake_recognition_now = 2000000, fake_recognition_clock_step;
bool fake_recognition_allocation_failure;
unsigned fake_recognition_allocations;
size_t fake_recognition_bytes;
static unsigned depth;
int64_t esp_timer_get_time(void)
{
    const int64_t now = fake_recognition_now;
    fake_recognition_now += fake_recognition_clock_step;
    return now;
}
void *heap_caps_malloc(size_t bytes, unsigned caps)
{
    assert(depth == 0 && (caps & MALLOC_CAP_SPIRAM) != 0);
    ++fake_recognition_allocations;
    if (fake_recognition_allocation_failure) return NULL;
    fake_recognition_bytes += bytes;
    return malloc(bytes);
}
void fake_enter_critical(portMUX_TYPE *lock) { (void)lock; assert(depth++ == 0); }
void fake_exit_critical(portMUX_TYPE *lock) { (void)lock; assert(depth-- == 1); }
