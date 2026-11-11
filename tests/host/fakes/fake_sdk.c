#include "fake_sdk.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

fake_sdk_t fake_sdk;

static bool control_fails(void)
{
    ++fake_sdk.control_calls;
    return fake_sdk.fail_all_controls || fake_sdk.control_calls == fake_sdk.fail_control_call;
}
static int set_exposure(sensor_t *sensor, int value)
{
    if (control_fails()) return -1;
    fake_sdk.manual_register = (fake_sdk.manual_register & ~1) | (value ? 0 : 1);
    sensor->status.aec = value; return 0;
}
static int set_gain(sensor_t *sensor, int value)
{
    if (control_fails()) return -1;
    fake_sdk.manual_register = (fake_sdk.manual_register & ~2) | (value ? 0 : 2);
    sensor->status.agc = value; return 0;
}
static int set_exposure_value(sensor_t *sensor, int value)
{
    if (control_fails()) return -1;
    if (value > fake_sdk.exposure_limit) value = fake_sdk.exposure_limit;
    fake_sdk.exposure_register = value << 4;
    sensor->status.aec_value = value; return 0;
}
static int set_gain_value(sensor_t *sensor, int value)
{
    if (control_fails()) return -1;
    if (value < 0) value = 0;
    if (value > 64) value = 64;
    fake_sdk.gain_register = value == 0 ? 0 : (value << 4) - 1;
    sensor->status.agc_gain = value; return 0;
}
static int set_white_balance(sensor_t *sensor, int value)
{
    if (control_fails()) return -1;
    fake_sdk.wb_register = value ? 1 : 0;
    sensor->status.awb = value; return 0;
}
static int get_register(sensor_t *sensor, int reg, int mask)
{
    (void)sensor;
    int value;
    switch (reg) {
    case 0x380e: value = fake_sdk.exposure_limit; break;
    case 0x3503: value = fake_sdk.manual_register; break;
    case 0x3500: value = fake_sdk.exposure_register ^ (fake_sdk.corrupt_manual_readback ? 16 : 0); break;
    case 0x350a: value = fake_sdk.gain_register; break;
    case 0x5001: value = fake_sdk.wb_register; break;
    default: abort();
    }
    return value < 0 ? value : value & mask;
}

static void require(bool condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "SDK boundary misuse: %s\n", message);
        abort();
    }
}

void fake_sdk_prepare_frame(int64_t source_us)
{
    require(!fake_sdk.leased, "preparing a buffer still owned by the consumer");
    memset(fake_sdk.pixels, 0x5a, sizeof(fake_sdk.pixels));
    fake_sdk.frame = (camera_fb_t) {
        .buf = fake_sdk.pixels,
        .len = sizeof(fake_sdk.pixels),
        .width = MONITOR_CAMERA_WIDTH,
        .height = MONITOR_CAMERA_HEIGHT,
        .format = PIXFORMAT_RGB565,
    };
    fake_sdk.frame.timestamp.tv_sec = (long)(source_us / INT64_C(1000000));
    fake_sdk.frame.timestamp.tv_usec = (long)(source_us % INT64_C(1000000));
}

void fake_sdk_reset(void)
{
    memset(&fake_sdk, 0, sizeof(fake_sdk));
    fake_sdk.psram = true;
    fake_sdk.sensor.id.PID = OV3660_PID;
    fake_sdk.exposure_limit = 1000;
    fake_sdk.sensor.status.aec = fake_sdk.sensor.status.agc = fake_sdk.sensor.status.awb = 1;
    fake_sdk.sensor.status.aec_value = 120; fake_sdk.sensor.status.agc_gain = 1;
    fake_sdk.exposure_register = 120 << 4; fake_sdk.gain_register = 15; fake_sdk.wb_register = 1;
    fake_sdk.sensor.set_exposure_ctrl = set_exposure;
    fake_sdk.sensor.set_gain_ctrl = set_gain;
    fake_sdk.sensor.set_aec_value = set_exposure_value;
    fake_sdk.sensor.set_agc_gain = set_gain_value;
    fake_sdk.sensor.set_whitebal = set_white_balance;
    fake_sdk.sensor.get_reg = get_register;
    fake_sdk.now_us = INT64_C(2000000);
    fake_sdk_prepare_frame(fake_sdk.now_us - 1000);
}

bool esp_psram_is_initialized(void) { return fake_sdk.psram; }
int64_t esp_timer_get_time(void) { return fake_sdk.now_us; }

void esp_fill_random(void *buffer, size_t length)
{
    uint8_t *bytes = buffer;
    for (size_t i = 0; i < length; ++i) {
        bytes[i] = (uint8_t)(0xa0 + i);
    }
}

esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level)
{
    if (fake_sdk.gpio_error != ESP_OK) {
        return fake_sdk.gpio_error;
    }
    require((unsigned)pin < 49, "GPIO outside the recorded chip range");
    fake_sdk.gpio_levels[pin] = level;
    return ESP_OK;
}

esp_err_t gpio_config(const gpio_config_t *config)
{
    fake_sdk.gpio_config = *config;
    return fake_sdk.gpio_error;
}

esp_err_t esp_camera_init(const camera_config_t *config)
{
    ++fake_sdk.initializations;
    require(!fake_sdk.initialized, "initializing an already initialized SDK");
    fake_sdk.config = *config;
    fake_sdk.initialized = fake_sdk.init_error == ESP_OK;
    return fake_sdk.init_error;
}

sensor_t *esp_camera_sensor_get(void)
{
    return fake_sdk.initialized && !fake_sdk.sensor_missing ? &fake_sdk.sensor : NULL;
}

esp_err_t esp_camera_deinit(void)
{
    ++fake_sdk.cleanups;
    require(!fake_sdk.leased, "deinitializing an outstanding SDK buffer");
    if (fake_sdk.deinit_error == ESP_OK) {
        fake_sdk.initialized = false;
    }
    return fake_sdk.deinit_error;
}

camera_fb_t *esp_camera_fb_get(void)
{
    ++fake_sdk.acquisitions;
    if (!fake_sdk.initialized || fake_sdk.timeout || fake_sdk.leased) {
        return NULL;
    }
    fake_sdk.leased = true;
    return &fake_sdk.frame;
}

void esp_camera_fb_return(camera_fb_t *frame)
{
    require(fake_sdk.leased && frame == &fake_sdk.frame, "returning an unowned buffer");
    ++fake_sdk.returns;
    fake_sdk.leased = false;
    /* Make accidental retention of released image content observable. */
    memset(fake_sdk.pixels, 0xdd, sizeof(fake_sdk.pixels));
}
