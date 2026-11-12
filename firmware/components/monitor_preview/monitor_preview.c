#include "monitor_preview.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "preview_lcd.h"
#include "preview_text.h"

#define IMAGE_BYTES (MONITOR_PREVIEW_WIDTH * MONITOR_PREVIEW_HEIGHT * 2U)
#define CANVAS_BYTES (MONITOR_PREVIEW_SCREEN_SIZE * MONITOR_PREVIEW_SCREEN_SIZE * 2U)
#define DRAW_TIMEOUT_US INT64_C(500000)
#define INIT_RETRY_US INT64_C(5000000)

typedef enum { SLOT_FREE, SLOT_WRITING, SLOT_PENDING, SLOT_READING } slot_state_t;
typedef struct {
    slot_state_t state;
    uint8_t *pixels;
    uint64_t sequence;
    int64_t source_us;
    uint8_t boot_id[MONITOR_CAMERA_BOOT_ID_BYTES];
    char title[25];
} preview_slot_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static monitor_preview_status_t s_status;
static preview_slot_t s_slots[MONITOR_PREVIEW_SLOTS];
static uint8_t *s_images;
static uint8_t *s_canvas;
static bool s_init_attempted;
static bool s_has_source;
static bool s_waiting_for_view;
static uint8_t s_boot_id[MONITOR_CAMERA_BOOT_ID_BYTES];
static uint64_t s_sequence;
static int64_t s_source_us;
/* The fields below are display-owner only. */
static bool s_lcd_ready;
static bool s_transfer;
static bool s_timeout_reported;
static int64_t s_draw_started_us;
static int64_t s_next_init_us;
static int64_t s_next_status_us;
static monitor_preview_state_t s_drawn_state;
static uint64_t s_drawn_sequence;
static int64_t s_drawn_source_us;
static uint8_t s_drawn_boot_id[MONITOR_CAMERA_BOOT_ID_BYTES];
static char s_network[2][25];
static char s_calibration[25];
static struct {
    bool enabled;
    monitor_panel_rect_t target, crop;
    monitor_panel_segments_t segments;
    char title[25];
} s_alignment;

void monitor_preview_set_calibration(const char *title)
{
    portENTER_CRITICAL(&s_lock);
    snprintf(s_calibration, sizeof(s_calibration), "%.24s", title == NULL ? "" : title);
    portEXIT_CRITICAL(&s_lock);
}

esp_err_t monitor_preview_set_alignment(const monitor_panel_rect_t *target,
                                       const monitor_panel_segments_t *segments, const char *title)
{
    if (target != NULL && (title == NULL || target->width < 4 || target->height < 4 ||
        target->width > MONITOR_CAMERA_WIDTH || target->height > MONITOR_CAMERA_HEIGHT ||
        target->x > MONITOR_CAMERA_WIDTH - target->width ||
        target->y > MONITOR_CAMERA_HEIGHT - target->height)) return ESP_ERR_INVALID_ARG;
    if (segments != NULL) {
        if (target == NULL || segments->present == 0 || segments->present > 127) return ESP_ERR_INVALID_ARG;
        for (unsigned bar = 0; bar < 7; ++bar) if ((segments->present & (1U << bar)) != 0) {
            if (!monitor_panel_quad_fits(&segments->segment[bar], target)) return ESP_ERR_INVALID_ARG;
            for (unsigned other = 0; other < bar; ++other)
                if ((segments->present & (1U << other)) != 0 &&
                    monitor_panel_quads_overlap(&segments->segment[bar], &segments->segment[other])) return ESP_ERR_INVALID_ARG;
        }
    }
    portENTER_CRITICAL(&s_lock);
    if (!s_status.initialized) { portEXIT_CRITICAL(&s_lock); return ESP_ERR_INVALID_STATE; }
    memset(&s_alignment, 0, sizeof(s_alignment));
    s_waiting_for_view = true;
    if (target != NULL) {
        s_alignment.enabled = true; s_alignment.target = *target;
        if (segments != NULL) s_alignment.segments = *segments;
        unsigned padding = (target->width > target->height ? target->width : target->height) / 3;
        if (padding < 8) padding = 8;
        const unsigned x = target->x > padding ? target->x - padding : 0;
        const unsigned y = target->y > padding ? target->y - padding : 0;
        unsigned right = target->x + target->width + padding;
        unsigned bottom = target->y + target->height + padding;
        if (right > MONITOR_CAMERA_WIDTH) right = MONITOR_CAMERA_WIDTH;
        if (bottom > MONITOR_CAMERA_HEIGHT) bottom = MONITOR_CAMERA_HEIGHT;
        s_alignment.crop = (monitor_panel_rect_t){x, y, right - x, bottom - y};
        snprintf(s_alignment.title, sizeof(s_alignment.title), "%.24s", title);
    }
    for (unsigned i = 0; i < MONITOR_PREVIEW_SLOTS; ++i)
        if (s_slots[i].state == SLOT_PENDING) s_slots[i].state = SLOT_FREE;
    portEXIT_CRITICAL(&s_lock);
    return ESP_OK;
}

static void outline_pixel(uint8_t *pixels, unsigned x, unsigned y)
{
    const size_t offset = 2 * (y * MONITOR_PREVIEW_WIDTH + x);
    pixels[offset] = 0xff; pixels[offset + 1] = 0xe0;
}

static void outline_line(uint8_t *pixels, int x, int y, int end_x, int end_y)
{
    const int dx = abs(end_x - x), sx = x < end_x ? 1 : -1;
    const int dy = -abs(end_y - y), sy = y < end_y ? 1 : -1;
    int error = dx + dy;
    for (;;) {
        outline_pixel(pixels, (unsigned)x, (unsigned)y);
        if (x == end_x && y == end_y) break;
        const int twice = 2 * error;
        if (twice >= dy) { error += dy; x += sx; }
        if (twice <= dx) { error += dx; y += sy; }
    }
}

void monitor_preview_set_network(const char *state, const char *detail)
{
    char lines[2][25];
    snprintf(lines[0], sizeof(lines[0]), "%.24s", state == NULL ? "" : state);
    snprintf(lines[1], sizeof(lines[1]), "%.24s", detail == NULL ? "" : detail);
    portENTER_CRITICAL(&s_lock);
    memcpy(s_network, lines, sizeof(s_network));
    portEXIT_CRITICAL(&s_lock);
}

esp_err_t monitor_preview_init(void)
{
    if (s_init_attempted) return ESP_ERR_INVALID_STATE;
    s_init_attempted = true;
    s_images = heap_caps_malloc(MONITOR_PREVIEW_SLOTS * IMAGE_BYTES,
                               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_canvas = heap_caps_malloc(CANVAS_BYTES,
                               MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (s_images == NULL || s_canvas == NULL) {
        heap_caps_free(s_images);
        heap_caps_free(s_canvas);
        s_images = NULL;
        s_canvas = NULL;
        return ESP_ERR_NO_MEM;
    }
    for (unsigned i = 0; i < MONITOR_PREVIEW_SLOTS; ++i) {
        s_slots[i].pixels = s_images + i * IMAGE_BYTES;
    }
    s_status.initialized = true;
    return ESP_OK;
}

esp_err_t monitor_preview_submit(const monitor_camera_frame_t *frame)
{
    if (frame == NULL || frame->data == NULL ||
        frame->width != MONITOR_CAMERA_WIDTH || frame->height != MONITOR_CAMERA_HEIGHT ||
        frame->length != MONITOR_CAMERA_FRAME_BYTES || frame->format != MONITOR_CAMERA_RGB565 ||
        frame->sequence == 0 || frame->capture_started_us <= 0) {
        return ESP_ERR_INVALID_ARG;
    }
    const int64_t started_us = esp_timer_get_time();
    if (frame->capture_started_us > started_us ||
        started_us - frame->capture_started_us > MONITOR_PREVIEW_MAX_AGE_US) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    preview_slot_t *slot = NULL;
    monitor_panel_rect_t crop = {0, 0, MONITOR_CAMERA_WIDTH, MONITOR_CAMERA_HEIGHT}, target = {0};
    bool alignment;
    monitor_panel_segments_t segments = {0};
    portENTER_CRITICAL(&s_lock);
    if (!s_status.initialized) {
        portEXIT_CRITICAL(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    const bool same_boot = s_has_source &&
                          memcmp(s_boot_id, frame->boot_id, sizeof(s_boot_id)) == 0;
    if (same_boot && (frame->sequence <= s_sequence || frame->capture_started_us <= s_source_us)) {
        portEXIT_CRITICAL(&s_lock);
        return ESP_ERR_INVALID_RESPONSE;
    }
    for (unsigned i = 0; i < MONITOR_PREVIEW_SLOTS; ++i) {
        if (s_slots[i].state == SLOT_FREE) {
            slot = &s_slots[i];
            slot->state = SLOT_WRITING;
            break;
        }
    }
    alignment = s_alignment.enabled;
    if (slot != NULL) {
        if (alignment) { crop = s_alignment.crop; target = s_alignment.target; segments = s_alignment.segments; }
        snprintf(slot->title, sizeof(slot->title), "%.24s", alignment ? s_alignment.title :
                 s_calibration[0] != 0 ? s_calibration : "CAMERA PREVIEW");
    }
    portEXIT_CRITICAL(&s_lock);
    if (slot == NULL) return ESP_ERR_INVALID_STATE;

    /* Reflect preview X for the USB-down LCD orientation. This is the prior
     * USB-up Y reflection rotated 180 degrees with the complete assembly,
     * preserving the stock camera position and native calibration coordinates.
     */
    unsigned width = MONITOR_PREVIEW_WIDTH, height = crop.height * width / crop.width;
    if (height > MONITOR_PREVIEW_HEIGHT) { height = MONITOR_PREVIEW_HEIGHT; width = crop.width * height / crop.height; }
    if (alignment && crop.width <= MONITOR_PREVIEW_WIDTH && crop.height <= MONITOR_PREVIEW_HEIGHT) {
        /* Whole-source-pixel blocks make focus easier to judge. Keep the full
         * contextual crop, centered, rather than filling the viewport with
         * alternating block widths at a fractional magnification. Oversized
         * crops still use the bounded nearest-neighbor reduction above. */
        unsigned zoom = MONITOR_PREVIEW_WIDTH / crop.width;
        if (zoom > MONITOR_PREVIEW_HEIGHT / crop.height) zoom = MONITOR_PREVIEW_HEIGHT / crop.height;
        width = crop.width * zoom; height = crop.height * zoom;
    }
    const unsigned dx = (MONITOR_PREVIEW_WIDTH - width) / 2, dy = (MONITOR_PREVIEW_HEIGHT - height) / 2;
    if (width != MONITOR_PREVIEW_WIDTH || height != MONITOR_PREVIEW_HEIGHT) memset(slot->pixels, 0, IMAGE_BYTES);
    for (unsigned y = 0; y < height; ++y) {
        const size_t source_row = (crop.y + (2 * y + 1) * crop.height / (2 * height)) * frame->width;
        for (unsigned x = 0; x < width; ++x) {
            const unsigned source_x = width - 1 - x;
            const size_t source = 2 * (source_row + crop.x + (2 * source_x + 1) * crop.width / (2 * width));
            const size_t destination = 2 * ((y + dy) * MONITOR_PREVIEW_WIDTH + x + dx);
            slot->pixels[destination] = frame->data[source];
            slot->pixels[destination + 1] = frame->data[source + 1];
        }
    }
    if (alignment && segments.present != 0) {
        for (unsigned bar = 0; bar < 7; ++bar) if ((segments.present & (1U << bar)) != 0) {
            int x[4], y[4];
            for (unsigned v = 0; v < 4; ++v) {
                const monitor_panel_point_t point = segments.segment[bar].corner[v];
                x[v] = (int)(dx + width - 1 - (2 * (point.x - crop.x) + 1) * width / (2 * crop.width));
                y[v] = (int)(dy + (2 * (point.y - crop.y) + 1) * height / (2 * crop.height));
            }
            for (unsigned v = 0; v < 4; ++v) outline_line(slot->pixels, x[v], y[v], x[(v + 1) % 4], y[(v + 1) % 4]);
        }
    } else if (alignment) {
        const unsigned left = dx + width - ((target.x + target.width - crop.x) * width + crop.width - 1) / crop.width;
        const unsigned right = dx + width - 1 - (target.x - crop.x) * width / crop.width;
        const unsigned top = dy + (target.y - crop.y) * height / crop.height;
        const unsigned bottom = dy + ((target.y + target.height - crop.y) * height + crop.height - 1) / crop.height - 1;
        for (unsigned x = left; x <= right; ++x) { outline_pixel(slot->pixels, x, top); outline_pixel(slot->pixels, x, bottom); }
        for (unsigned y = top; y <= bottom; ++y) { outline_pixel(slot->pixels, left, y); outline_pixel(slot->pixels, right, y); }
    }
    slot->sequence = frame->sequence;
    slot->source_us = frame->capture_started_us;
    memcpy(slot->boot_id, frame->boot_id, sizeof(slot->boot_id));
    const int64_t elapsed_us = esp_timer_get_time() - started_us;
    portENTER_CRITICAL(&s_lock);
    for (unsigned i = 0; i < MONITOR_PREVIEW_SLOTS; ++i) {
        if (s_slots[i].state == SLOT_PENDING) {
            s_slots[i].state = SLOT_FREE;
            ++s_status.replaced;
        }
    }
    slot->state = SLOT_PENDING;
    s_waiting_for_view = false;
    s_has_source = true;
    s_sequence = frame->sequence;
    s_source_us = frame->capture_started_us;
    memcpy(s_boot_id, frame->boot_id, sizeof(s_boot_id));
    ++s_status.submitted;
    s_status.capture_error = ESP_OK;
    if (elapsed_us > s_status.max_submit_us) s_status.max_submit_us = elapsed_us;
    portEXIT_CRITICAL(&s_lock);
    return ESP_OK;
}

esp_err_t monitor_preview_capture_failed(esp_err_t error)
{
    if (error == ESP_OK) return ESP_ERR_INVALID_ARG;
    portENTER_CRITICAL(&s_lock);
    if (!s_status.initialized) {
        portEXIT_CRITICAL(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    s_status.capture_error = error;
    for (unsigned i = 0; i < MONITOR_PREVIEW_SLOTS; ++i) {
        if (s_slots[i].state == SLOT_PENDING) s_slots[i].state = SLOT_FREE;
    }
    portEXIT_CRITICAL(&s_lock);
    return ESP_OK;
}

static void compose(preview_slot_t *slot, monitor_preview_state_t state, int64_t now_us)
{
    memset(s_canvas, 0, CANVAS_BYTES);
    char network[2][25];
    esp_err_t capture_error;
    portENTER_CRITICAL(&s_lock);
    memcpy(network, s_network, sizeof(network));
    capture_error = s_status.capture_error;
    portEXIT_CRITICAL(&s_lock);
    if (network[0][0] == 0) preview_text(s_canvas, 114, 17, "UP", 0xffff);
    else {
        preview_text(s_canvas, (240 - (unsigned)strlen(network[0]) * 6) / 2, 17, network[0], 0xffff);
        preview_text(s_canvas, (240 - (unsigned)strlen(network[1]) * 6) / 2, 27, network[1], 0xffff);
    }
    const char *title = slot == NULL ? "CAMERA PREVIEW" : slot->title;
    if (state == MONITOR_PREVIEW_WAITING) title = "WAITING";
    if (state == MONITOR_PREVIEW_STALE) title = "STALE";
    if (state == MONITOR_PREVIEW_CAPTURE_ERROR) title = "CAMERA ERROR";
    if (state == MONITOR_PREVIEW_CAPTURE_ERROR && capture_error == ESP_ERR_NOT_FINISHED) title = "CAMERA SETTLING";
    preview_text(s_canvas, (240 - (unsigned)strlen(title) * 6) / 2, 39, title,
                 state == MONITOR_PREVIEW_LIVE ? 0xffff : 0xf800);
    if (slot != NULL && state == MONITOR_PREVIEW_LIVE) {
        for (unsigned y = 0; y < MONITOR_PREVIEW_HEIGHT; ++y) {
            memcpy(s_canvas + 2 * ((y + MONITOR_PREVIEW_IMAGE_Y) * 240 + MONITOR_PREVIEW_IMAGE_X),
                   slot->pixels + 2 * y * MONITOR_PREVIEW_WIDTH, MONITOR_PREVIEW_WIDTH * 2);
        }
    }
    preview_text(s_canvas, 11, 116, "L", 0xffff);
    preview_text(s_canvas, 224, 116, "R", 0xffff);
    if (state == MONITOR_PREVIEW_LIVE) {
        char text[40];
        snprintf(text, sizeof(text), "FRAME %" PRIu64, slot->sequence);
        preview_text(s_canvas, (240 - (unsigned)strlen(text) * 6) / 2, 198, text, 0xffff);
        snprintf(text, sizeof(text), "AGE AT DRAW %" PRId64 " MS", (now_us - slot->source_us) / 1000);
        preview_text(s_canvas, (240 - (unsigned)strlen(text) * 6) / 2, 210, text, 0xffff);
    } else {
        preview_text(s_canvas, 63, 116, "NO CURRENT IMAGE", 0xf800);
    }
    /* Labels distinguish color order from a reflected display's bar positions. */
    preview_text(s_canvas, 97, 219, "R", 0xffff);
    preview_text(s_canvas, 117, 219, "G", 0xffff);
    preview_text(s_canvas, 137, 219, "B", 0xffff);
    preview_fill(s_canvas, 90, 229, 20, 3, 0xf800);
    preview_fill(s_canvas, 110, 229, 20, 3, 0x07e0);
    preview_fill(s_canvas, 130, 229, 20, 3, 0x001f);
}

void monitor_preview_step(void)
{
    portENTER_CRITICAL(&s_lock);
    const bool initialized = s_status.initialized;
    portEXIT_CRITICAL(&s_lock);
    if (!initialized) return;
    int64_t now_us = esp_timer_get_time();
    if (s_transfer) {
        if (!preview_lcd_complete()) {
            if (!s_timeout_reported && now_us - s_draw_started_us >= DRAW_TIMEOUT_US) {
                s_timeout_reported = true;
                portENTER_CRITICAL(&s_lock);
                ++s_status.draw_timeouts;
                s_status.display_error = ESP_ERR_TIMEOUT;
                portEXIT_CRITICAL(&s_lock);
            }
            return; /* The DMA canvas remains borrowed, including after timeout. */
        }
        s_transfer = false;
        portENTER_CRITICAL(&s_lock);
        s_status.transfer_pending = false;
        if (s_drawn_state == MONITOR_PREVIEW_LIVE) {
            ++s_status.rendered;
            s_status.last_rendered_sequence = s_drawn_sequence;
            s_status.last_rendered_capture_us = s_drawn_source_us;
            memcpy(s_status.last_rendered_boot_id, s_drawn_boot_id, sizeof(s_drawn_boot_id));
        }
        s_status.display_error = ESP_OK;
        portEXIT_CRITICAL(&s_lock);
    }
    if (!s_lcd_ready) {
        if (now_us < s_next_init_us) return;
        const esp_err_t error = preview_lcd_init();
        portENTER_CRITICAL(&s_lock);
        s_status.display_error = error;
        s_status.display_ready = error == ESP_OK;
        if (error != ESP_OK) ++s_status.draw_failures;
        portEXIT_CRITICAL(&s_lock);
        if (error != ESP_OK) {
            s_next_init_us = esp_timer_get_time() + INIT_RETRY_US;
            return;
        }
        s_lcd_ready = true;
        now_us = esp_timer_get_time(); /* Native init may have consumed the source's lifetime. */
    }

    preview_slot_t *slot = NULL;
    portENTER_CRITICAL(&s_lock);
    monitor_preview_state_t state = MONITOR_PREVIEW_WAITING;
    if (s_status.capture_error != ESP_OK) state = MONITOR_PREVIEW_CAPTURE_ERROR;
    else if (s_waiting_for_view) state = MONITOR_PREVIEW_WAITING;
    else if (s_has_source) state = now_us - s_source_us > MONITOR_PREVIEW_MAX_AGE_US ?
                                  MONITOR_PREVIEW_STALE : MONITOR_PREVIEW_LIVE;
    for (unsigned i = 0; i < MONITOR_PREVIEW_SLOTS; ++i) {
        if (s_slots[i].state == SLOT_PENDING) {
            if (state == MONITOR_PREVIEW_LIVE && now_us >= s_slots[i].source_us &&
                now_us - s_slots[i].source_us <= MONITOR_PREVIEW_MAX_AGE_US) {
                slot = &s_slots[i];
                slot->state = SLOT_READING;
            } else {
                s_slots[i].state = SLOT_FREE;
                ++s_status.expired;
            }
        }
    }
    s_status.state = state;
    portEXIT_CRITICAL(&s_lock);
    if (slot == NULL && state == MONITOR_PREVIEW_LIVE) return; /* Keep LCD GRAM; never renew source time. */
    if (slot == NULL && state == s_drawn_state && now_us < s_next_status_us) return;
    compose(slot, state, now_us);
    s_drawn_sequence = slot == NULL ? 0 : slot->sequence;
    s_drawn_source_us = slot == NULL ? 0 : slot->source_us;
    s_drawn_state = state;
    if (slot != NULL) {
        memcpy(s_drawn_boot_id, slot->boot_id, sizeof(s_drawn_boot_id));
        portENTER_CRITICAL(&s_lock);
        slot->state = SLOT_FREE;
        portEXIT_CRITICAL(&s_lock);
    }
    const esp_err_t error = preview_lcd_begin(s_canvas);
    portENTER_CRITICAL(&s_lock);
    s_status.display_error = error;
    if (error != ESP_OK) ++s_status.draw_failures;
    s_status.transfer_pending = error == ESP_OK;
    portEXIT_CRITICAL(&s_lock);
    if (error == ESP_OK) {
        s_transfer = true;
        s_timeout_reported = false;
        s_draw_started_us = esp_timer_get_time();
    }
    s_next_status_us = now_us + DRAW_TIMEOUT_US;
}

esp_err_t monitor_preview_get_status(monitor_preview_status_t *status)
{
    if (status == NULL) return ESP_ERR_INVALID_ARG;
    portENTER_CRITICAL(&s_lock);
    *status = s_status;
    portEXIT_CRITICAL(&s_lock);
    return ESP_OK;
}
