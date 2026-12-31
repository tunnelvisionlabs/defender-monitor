#include "monitor_recognition.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

/* Conservative red separation for this RGB565 profile. The gap between on and
 * off deliberately leaves marginal bars unknown. These are configured optical
 * thresholds, not a confidence probability or a measured accuracy guarantee. */
#define RED_MIN 64U
#define RED_SEPARATION 32U
#define BRIGHT_RED_MIN 96U
#define GUARD_PIXELS 3
#define ON_PERCENT 35U
#define OFF_PERCENT 5U
#define UNEXPLAINED_PERCENT 8U
#define O_MASK 0x3fU
#define F_MASK 0x71U
#define P_MASK 0x73U
#define GUARDED 0x80U
#define HORIZONTAL 0x40U
#define OUTLINE 0x20U
#define LABEL_MASK 0x1fU

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static monitor_observation_t s_observation;
/* Only the producer touches the map, geometry, and temporal candidate. */
static uint8_t *s_map;
static monitor_calibration_profile_t s_profile;
static uint32_t s_revision, s_camera_revision;
static bool s_initialized, s_geometry_valid, s_off_confirmed;
static uint64_t s_seen_sequence, s_off_frames;
static int64_t s_seen_source, s_off_start, s_off_last;
static unsigned s_areas[3][7];

static bool inside(const monitor_panel_quad_t *quad, int x, int y)
{
    bool positive = false, negative = false;
    for (unsigned i = 0; i < 4; ++i) {
        const monitor_panel_point_t a = quad->corner[i], b = quad->corner[(i + 1) % 4];
        const int cross = ((int)b.x - a.x) * (y - a.y) - ((int)b.y - a.y) * (x - a.x);
        positive |= cross > 0; negative |= cross < 0;
    }
    return !(positive && negative);
}

static bool inside_core(const monitor_panel_quad_t *quad, int x, int y)
{
    int cx = 0, cy = 0;
    for (unsigned i = 0; i < 4; ++i) { cx += quad->corner[i].x; cy += quad->corner[i].y; }
    bool positive = false, negative = false;
    for (unsigned i = 0; i < 4; ++i) {
        const monitor_panel_point_t a = quad->corner[i], b = quad->corner[(i + 1) % 4];
        /* Inverse of a 1/2 scale about the vertex centroid, in exact quarter
         * pixels. Sampling the center avoids adjacent-bar halos at the tips.
         * Keep the full outline separately for background/extra-stroke checks. */
        const int cross = ((int)b.x - a.x) * (8 * y - cy - 4 * a.y) -
                          ((int)b.y - a.y) * (8 * x - cx - 4 * a.x);
        positive |= cross > 0; negative |= cross < 0;
    }
    return !(positive && negative);
}

static bool valid_box(const monitor_panel_rect_t *box)
{
    return box->width >= 4 && box->height >= 4 && box->x < 320 && box->y < 240 &&
           box->width <= 320 - box->x && box->height <= 240 - box->y;
}

static bool prepare(const monitor_calibration_profile_t *profile)
{
    memset(s_map, 0, MONITOR_RECOGNITION_WORKSPACE_BYTES);
    memset(s_areas, 0, sizeof(s_areas));
    for (unsigned d = 0; d < 3; ++d) {
        const monitor_panel_rect_t *box = &profile->digits[d];
        const monitor_panel_segments_t *bars = &profile->digit_segments[d];
        if (!valid_box(box) || (bars->present & ~127U) != 0) return false;
        for (unsigned other = 0; other < d; ++other) {
            const monitor_panel_rect_t *b = &profile->digits[other];
            if (box->x < b->x + b->width && b->x < box->x + box->width &&
                box->y < b->y + b->height && b->y < box->y + box->height) return false;
        }
        for (unsigned bar = 0; bar < 7; ++bar) {
            if ((bars->present & (1U << bar)) == 0) continue;
            const monitor_panel_quad_t *quad = &bars->segment[bar];
            if (!monitor_panel_quad_fits(quad, box)) return false;
            for (unsigned previous = 0; previous < bar; ++previous)
                if ((bars->present & (1U << previous)) != 0 &&
                    monitor_panel_quads_overlap(quad, &bars->segment[previous])) return false;
            unsigned left = 319, right = 0, top = 239, bottom = 0;
            for (unsigned c = 0; c < 4; ++c) {
                if (quad->corner[c].x < left) left = quad->corner[c].x;
                if (quad->corner[c].x > right) right = quad->corner[c].x;
                if (quad->corner[c].y < top) top = quad->corner[c].y;
                if (quad->corner[c].y > bottom) bottom = quad->corner[c].y;
            }
            for (unsigned y = top; y <= bottom; ++y) for (unsigned x = left; x <= right; ++x) {
                if (!inside(quad, (int)x, (int)y)) continue;
                const unsigned index = y * 320 + x;
                s_map[index] |= OUTLINE;
                /* Shared perimeter pixels are assigned once. */
                if ((s_map[index] & LABEL_MASK) == 0 && inside_core(quad, (int)x, (int)y)) {
                    s_map[index] |= (uint8_t)(1 + 7 * d + bar); ++s_areas[d][bar];
                }
            }
            if (s_areas[d][bar] < 4) return false;
        }
        /* Separable sliding windows bound halo-map preparation to two linear
         * passes instead of 49 PSRAM writes per sample. Bits used by one pass
         * are distinct, so newly guarded pixels cannot propagate the dilation.
         * The exact illumination sample labels remain unchanged. */
        for (unsigned y = box->y; y < box->y + box->height; ++y) {
            unsigned count = 0;
            for (unsigned x = box->x; x <= box->x + GUARD_PIXELS && x < box->x + box->width; ++x)
                count += (s_map[y * 320 + x] & OUTLINE) != 0;
            for (unsigned x = box->x; x < box->x + box->width; ++x) {
                if (count != 0) s_map[y * 320 + x] |= HORIZONTAL;
                if (x >= box->x + GUARD_PIXELS) count -= (s_map[y * 320 + x - GUARD_PIXELS] & OUTLINE) != 0;
                if (x + GUARD_PIXELS + 1 < box->x + box->width)
                    count += (s_map[y * 320 + x + GUARD_PIXELS + 1] & OUTLINE) != 0;
            }
        }
        for (unsigned x = box->x; x < box->x + box->width; ++x) {
            unsigned count = 0;
            for (unsigned y = box->y; y <= box->y + GUARD_PIXELS && y < box->y + box->height; ++y)
                count += (s_map[y * 320 + x] & HORIZONTAL) != 0;
            for (unsigned y = box->y; y < box->y + box->height; ++y) {
                if (count != 0) s_map[y * 320 + x] |= GUARDED;
                if (y >= box->y + GUARD_PIXELS) count -= (s_map[(y - GUARD_PIXELS) * 320 + x] & HORIZONTAL) != 0;
                if (y + GUARD_PIXELS + 1 < box->y + box->height)
                    count += (s_map[(y + GUARD_PIXELS + 1) * 320 + x] & HORIZONTAL) != 0;
            }
        }
    }
    s_profile = *profile;
    return true;
}

static bool supports(const uint8_t known[3], const unsigned masks[3])
{
    for (unsigned d = 0; d < 3; ++d)
        if (masks[d] != 0 && known[d] != 127U) return false;
    return true;
}

static bool matches(const monitor_observation_t *value, const unsigned masks[3],
                     const unsigned bright[3], const unsigned outside[3])
{
    if (!supports(value->known, masks)) return false;
    for (unsigned d = 0; d < 3; ++d) {
        if (value->uncertain[d] != 0 || value->on[d] != masks[d]) return false;
        if (masks[d] == 0) {
            if (bright[d] > 2) return false;
        } else if (outside[d] > 2 && outside[d] * 100U > bright[d] * UNEXPLAINED_PERCENT) return false;
    }
    return true;
}

static monitor_panel_state_t classify(const monitor_camera_frame_t *frame, monitor_observation_t *value)
{
    unsigned count[3][7] = {{0}}, bright[3] = {0}, outside[3] = {0};
    for (unsigned d = 0; d < 3; ++d) {
        const monitor_panel_rect_t *box = &s_profile.digits[d];
        value->known[d] = s_profile.digit_segments[d].present;
        for (unsigned y = box->y; y < box->y + box->height; ++y)
            for (unsigned x = box->x; x < box->x + box->width; ++x) {
                const unsigned index = y * 320 + x;
                const unsigned pixel = ((unsigned)frame->data[2 * index] << 8) | frame->data[2 * index + 1];
                const unsigned red = (pixel >> 11) * 255U / 31U;
                const unsigned green = ((pixel >> 5) & 63U) * 255U / 63U;
                const unsigned blue = (pixel & 31U) * 255U / 31U;
                if (red < RED_MIN || red < green + RED_SEPARATION || red < blue + RED_SEPARATION) continue;
                const unsigned label = s_map[index] & LABEL_MASK;
                if (label != 0) ++count[(label - 1) / 7][(label - 1) % 7];
                if (red >= BRIGHT_RED_MIN) {
                    ++bright[d];
                    if ((s_map[index] & GUARDED) == 0) ++outside[d];
                }
            }
        for (unsigned bar = 0; bar < 7; ++bar) {
            if ((value->known[d] & (1U << bar)) == 0) continue;
            if (count[d][bar] * 100U >= s_areas[d][bar] * ON_PERCENT) value->on[d] |= (uint8_t)(1U << bar);
            else if (count[d][bar] * 100U > s_areas[d][bar] * OFF_PERCENT) value->uncertain[d] |= (uint8_t)(1U << bar);
        }
    }
    static const unsigned left_pf[3] = {P_MASK, F_MASK, 0}, right_pf[3] = {0, P_MASK, F_MASK};
    static const unsigned off[3] = {O_MASK, F_MASK, F_MASK};
    value->pf_calibrated = supports(value->known, left_pf) || supports(value->known, right_pf);
    if (matches(value, left_pf, bright, outside) || matches(value, right_pf, bright, outside))
        return MONITOR_PANEL_PRESSURE_FAULT;
    return matches(value, off, bright, outside) ? MONITOR_PANEL_OFF : MONITOR_PANEL_UNKNOWN;
}

void monitor_recognition_init(const uint8_t boot_id[MONITOR_CAMERA_BOOT_ID_BYTES])
{
    if (s_initialized) return;
    s_initialized = true;
    if (boot_id != NULL) memcpy(s_observation.boot_id, boot_id, sizeof(s_observation.boot_id));
    s_map = heap_caps_malloc(MONITOR_RECOGNITION_WORKSPACE_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_observation.validity = s_map == NULL ? MONITOR_OBSERVATION_NO_MEMORY : MONITOR_OBSERVATION_NO_SOURCE;
    s_observation.current.age_us = s_observation.last_confirmed.age_us = -1;
    s_observation.workspace_bytes = s_map == NULL ? 0 : MONITOR_RECOGNITION_WORKSPACE_BYTES;
}

static void publish(monitor_observation_t *value, int64_t began)
{
    const int64_t now = esp_timer_get_time();
    value->last_process_us = now - began;
    if (value->last_process_us > value->max_process_us) value->max_process_us = value->last_process_us;
    if (value->validity == MONITOR_OBSERVATION_FRESH) {
        if (now < value->current.source_us || now - value->current.source_us > MONITOR_CAMERA_MAX_AGE_US) {
            value->validity = MONITOR_OBSERVATION_STALE; value->current.state = MONITOR_PANEL_UNKNOWN;
            s_off_frames = 0; s_off_confirmed = false;
        } else value->last_confirmed = value->current;
    }
    if (value->validity != MONITOR_OBSERVATION_FRESH) ++value->degraded;
    else if (value->current.state == MONITOR_PANEL_OFF) ++value->confirmed_off;
    else if (value->current.state == MONITOR_PANEL_PRESSURE_FAULT) ++value->confirmed_pf;
    portENTER_CRITICAL(&s_lock); s_observation = *value; portEXIT_CRITICAL(&s_lock);
}

void monitor_recognition_observe(const monitor_camera_frame_t *frame,
                                  const monitor_calibration_profile_t *profile, uint32_t revision)
{
    const int64_t began = esp_timer_get_time();
    monitor_observation_t value;
    portENTER_CRITICAL(&s_lock); value = s_observation; portEXIT_CRITICAL(&s_lock);
    value.current.state = MONITOR_PANEL_UNKNOWN;
    memset(value.on, 0, sizeof(value.on)); memset(value.uncertain, 0, sizeof(value.uncertain));
    if (!s_initialized || s_map == NULL) {
        value.validity = MONITOR_OBSERVATION_NO_MEMORY; publish(&value, began); return;
    }
    value.validity = MONITOR_OBSERVATION_UNAVAILABLE;
    if (frame == NULL) goto invalid;
    value.validity = MONITOR_OBSERVATION_INVALID_SOURCE;
    if (frame->data == NULL || frame->length != MONITOR_CAMERA_FRAME_BYTES || frame->width != 320 ||
        frame->height != 240 || frame->format != MONITOR_CAMERA_RGB565 || frame->sequence == 0 ||
        frame->capture_started_us <= 0 || frame->delivered_us < frame->capture_started_us ||
        frame->delivered_us > began || frame->capture_started_us > began) goto invalid;
    if (memcmp(value.boot_id, frame->boot_id, sizeof(value.boot_id)) != 0) {
        memcpy(value.boot_id, frame->boot_id, sizeof(value.boot_id));
        value.last_confirmed = (monitor_panel_result_t){.age_us = -1};
        s_seen_sequence = 0; s_seen_source = 0; s_revision = 0; s_off_frames = 0; s_off_confirmed = false;
    }
    if (frame->sequence <= s_seen_sequence || frame->capture_started_us <= s_seen_source) goto invalid;
    s_seen_sequence = frame->sequence; s_seen_source = frame->capture_started_us;
    value.current = (monitor_panel_result_t){.sequence = frame->sequence, .source_us = frame->capture_started_us,
        .window_start_us = frame->capture_started_us, .calibration_revision = revision,
        .camera_revision = frame->controls_revision};
    value.validity = MONITOR_OBSERVATION_STALE;
    if (began - frame->capture_started_us > MONITOR_CAMERA_MAX_AGE_US) goto invalid;
    value.validity = MONITOR_OBSERVATION_UNCALIBRATED;
    if (profile == NULL || revision == 0 || frame->controls_revision == 0) {
        s_revision = 0; value.pf_calibrated = false; memset(value.known, 0, sizeof(value.known)); goto invalid;
    }
    if (revision != s_revision || frame->controls_revision != s_camera_revision) {
        s_revision = revision; s_camera_revision = frame->controls_revision; s_off_frames = 0; s_off_confirmed = false;
        s_geometry_valid = prepare(profile);
        memset(value.known, 0, sizeof(value.known)); value.pf_calibrated = false;
    }
    value.validity = MONITOR_OBSERVATION_INVALID_CALIBRATION;
    if (!s_geometry_valid) goto invalid;
    ++value.processed;
    const monitor_panel_state_t state = classify(frame, &value);
    value.validity = MONITOR_OBSERVATION_UNREADABLE;
    if (state == MONITOR_PANEL_UNKNOWN) {
        for (unsigned d = 0; d < 3; ++d)
            if (value.known[d] != 127U) value.validity = MONITOR_OBSERVATION_INCOMPLETE_CALIBRATION;
        goto invalid;
    }
    if (state == MONITOR_PANEL_OFF) {
        if (s_off_frames == 0 || frame->capture_started_us - s_off_last > MONITOR_CAMERA_MAX_AGE_US) {
            s_off_frames = 0; s_off_confirmed = false; s_off_start = frame->capture_started_us;
        }
        const int64_t previous_source = s_off_last;
        if (s_off_frames < 3) ++s_off_frames;
        s_off_last = frame->capture_started_us;
        value.validity = MONITOR_OBSERVATION_CONFIRMING;
        if (!s_off_confirmed && (s_off_frames < 3 || s_off_last - s_off_start < MONITOR_RECOGNITION_RECOVERY_US)) {
            publish(&value, began); return;
        }
        /* The first confirmation spans >=500 ms and <=1.5 s. Continuing OFF
         * uses the previous qualifying source; keep actual acquisition times,
         * never a fabricated timestamp or an indefinitely growing window. */
        value.current.window_start_us = s_off_confirmed ? previous_source : s_off_start;
        s_off_confirmed = true;
    } else { s_off_frames = 0; s_off_confirmed = false; }
    value.current.state = state; value.validity = MONITOR_OBSERVATION_FRESH;
    publish(&value, began); return;
invalid:
    s_off_frames = 0; s_off_confirmed = false;
    publish(&value, began);
}

static void age_result(monitor_panel_result_t *result, int64_t now)
{
    result->age_us = result->sequence == 0 || now < result->source_us ? -1 : now - result->source_us;
}

void monitor_recognition_get(monitor_observation_t *value)
{
    if (value == NULL) return;
    portENTER_CRITICAL(&s_lock); *value = s_observation; portEXIT_CRITICAL(&s_lock);
    const int64_t now = esp_timer_get_time();
    age_result(&value->current, now); age_result(&value->last_confirmed, now);
    if (value->validity == MONITOR_OBSERVATION_FRESH &&
        (value->current.age_us < 0 || value->current.age_us > MONITOR_CAMERA_MAX_AGE_US)) {
        value->validity = MONITOR_OBSERVATION_STALE; value->current.state = MONITOR_PANEL_UNKNOWN;
    }
}

static const char *state_name(monitor_panel_state_t state)
{
    return state == MONITOR_PANEL_OFF ? "off" : state == MONITOR_PANEL_PRESSURE_FAULT ? "pressure_fault" : "unknown";
}

size_t monitor_recognition_json(char *output, size_t capacity)
{
    if (output == NULL || capacity == 0) return 0;
    monitor_observation_t value; monitor_recognition_get(&value);
    static const char *const validity[] = {"no_source", "fresh", "unreadable", "uncalibrated", "invalid_calibration",
        "invalid_source", "unavailable", "stale", "no_memory", "confirming", "incomplete_calibration"};
    char boot[33];
    for (unsigned i = 0; i < 16; ++i) snprintf(boot + 2 * i, 3, "%02x", value.boot_id[i]);
    const monitor_panel_result_t *c = &value.current, *h = &value.last_confirmed;
    const int count = snprintf(output, capacity,
        "{\"protocol\":1,\"boot_id\":\"%s\",\"validity\":\"%s\",\"state\":\"%s\","
        "\"sequence\":%" PRIu64 ",\"source_us\":%" PRId64 ",\"age_us\":%" PRId64 ","
        "\"window_start_us\":%" PRId64 ",\"calibration_revision\":%u,\"camera_revision\":%u,"
        "\"last_confirmed\":{\"state\":\"%s\",\"sequence\":%" PRIu64 ",\"source_us\":%" PRId64 ",\"age_us\":%" PRId64 ","
        "\"window_start_us\":%" PRId64 ",\"calibration_revision\":%u,\"camera_revision\":%u},"
        "\"pf_calibrated\":%s,\"known\":[%u,%u,%u],\"on\":[%u,%u,%u],\"uncertain\":[%u,%u,%u],"
        "\"processed\":%" PRIu64 ",\"confirmed_off\":%" PRIu64 ",\"confirmed_pf\":%" PRIu64 ",\"degraded\":%" PRIu64 ","
        "\"last_process_us\":%" PRId64 ",\"max_process_us\":%" PRId64 ",\"workspace_bytes\":%u}",
        boot, validity[value.validity], state_name(c->state), c->sequence, c->source_us, c->age_us,
        c->window_start_us, (unsigned)c->calibration_revision, (unsigned)c->camera_revision,
        state_name(h->state), h->sequence, h->source_us, h->age_us, h->window_start_us,
        (unsigned)h->calibration_revision, (unsigned)h->camera_revision, value.pf_calibrated ? "true" : "false",
        value.known[0], value.known[1], value.known[2], value.on[0], value.on[1], value.on[2],
        value.uncertain[0], value.uncertain[1], value.uncertain[2], value.processed,
        value.confirmed_off, value.confirmed_pf, value.degraded,
        value.last_process_us, value.max_process_us, (unsigned)value.workspace_bytes);
    return count > 0 && (size_t)count < capacity ? (size_t)count : 0;
}
