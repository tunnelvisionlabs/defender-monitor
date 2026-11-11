#include "calibration_profile.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

cJSON *calibration_json_parse(const char *input, size_t length)
{
    if (input == NULL || length == 0 || length > MONITOR_CALIBRATION_JSON_MAX ||
        memchr(input, 0, length) != NULL) return NULL;
    /* Bound parser recursion and node growth before allocating. This is only
     * a resource precheck; cJSON still validates the actual JSON grammar. */
    unsigned depth = 0, tokens = 1;
    bool quoted = false, escaped = false;
    for (size_t i = 0; i < length; ++i) {
        const char ch = input[i];
        if (i + 6 <= length && memcmp(input + i, "\\u0000", 6) == 0) return NULL;
        if (quoted) {
            if (escaped) escaped = false;
            else if (ch == '\\') escaped = true;
            else if (ch == '"') quoted = false;
        } else if (ch == '"') quoted = true;
        else if (ch == '{' || ch == '[') {
            if (++depth > 8 || ++tokens > 384) return NULL;
        } else if (ch == '}' || ch == ']') {
            if (depth == 0) return NULL;
            --depth;
        } else if (ch == ',' && ++tokens > 384) return NULL;
    }
    if (depth != 0 || quoted) return NULL;
    const char *end = NULL;
    cJSON *root = cJSON_ParseWithLengthOpts(input, length, &end, false);
    if (root == NULL) return NULL;
    while (end < input + length && (*end == ' ' || *end == '\r' || *end == '\n' || *end == '\t')) ++end;
    if (end != input + length) { cJSON_Delete(root); return NULL; }
    return root;
}

bool calibration_keys(const cJSON *object, const char *const *keys, unsigned count)
{
    if (!cJSON_IsObject(object) || cJSON_GetArraySize(object) != (int)count) return false;
    for (unsigned i = 0; i < count; ++i) {
        unsigned found = 0;
        for (const cJSON *child = object->child; child != NULL; child = child->next)
            if (child->string != NULL && strcmp(child->string, keys[i]) == 0) ++found;
        if (found != 1) return false;
    }
    return true;
}

bool calibration_integer(const cJSON *number, int minimum, int maximum, int *value)
{
    if (!cJSON_IsNumber(number) || !isfinite(number->valuedouble) ||
        number->valuedouble < minimum || number->valuedouble > maximum ||
        number->valuedouble != (int)number->valuedouble) return false;
    *value = (int)number->valuedouble;
    return true;
}

bool calibration_controls(const cJSON *object, int maximum, monitor_camera_controls_t *controls)
{
    static const char *const keys[] = {"auto_exposure", "auto_gain", "auto_white_balance", "exposure_code", "gain_code"};
    if (!calibration_keys(object, keys, 5)) return false;
    const cJSON *ae = cJSON_GetObjectItemCaseSensitive(object, keys[0]);
    const cJSON *ag = cJSON_GetObjectItemCaseSensitive(object, keys[1]);
    const cJSON *wb = cJSON_GetObjectItemCaseSensitive(object, keys[2]);
    int exposure, gain;
    if (!cJSON_IsBool(ae) || !cJSON_IsBool(ag) || !cJSON_IsBool(wb) || maximum <= 0 ||
        !calibration_integer(cJSON_GetObjectItemCaseSensitive(object, keys[3]), 0, maximum, &exposure) ||
        !calibration_integer(cJSON_GetObjectItemCaseSensitive(object, keys[4]), 0, 64, &gain)) return false;
    *controls = (monitor_camera_controls_t){cJSON_IsTrue(ae), cJSON_IsTrue(ag), cJSON_IsTrue(wb), exposure, gain};
    return true;
}

static bool rectangle(const cJSON *array, monitor_panel_rect_t *rect)
{
    if (!cJSON_IsArray(array) || cJSON_GetArraySize(array) != 4) return false;
    int values[4];
    for (unsigned i = 0; i < 4; ++i)
        if (!calibration_integer(cJSON_GetArrayItem(array, (int)i), i < 2 ? 0 : 4,
                                  i % 2 == 0 ? 320 : 240, &values[i])) return false;
    if (values[0] + values[2] > 320 || values[1] + values[3] > 240) return false;
    *rect = (monitor_panel_rect_t){(unsigned)values[0], (unsigned)values[1],
                                  (unsigned)values[2], (unsigned)values[3]};
    return true;
}

static bool digit_segments(const cJSON *array, monitor_calibration_profile_t *profile)
{
    if (!cJSON_IsArray(array) || cJSON_GetArraySize(array) != 3) return false;
    for (unsigned digit = 0; digit < 3; ++digit) {
        const cJSON *segments = cJSON_GetArrayItem(array, (int)digit);
        if (!cJSON_IsArray(segments) || cJSON_GetArraySize(segments) != 7) return false;
        for (unsigned bar = 0; bar < 7; ++bar) {
            const cJSON *quad = cJSON_GetArrayItem(segments, (int)bar);
            if (cJSON_IsNull(quad)) continue;
            if (!cJSON_IsArray(quad) || cJSON_GetArraySize(quad) != 4) return false;
            monitor_panel_quad_t *next = &profile->digit_segments[digit].segment[bar];
            for (unsigned corner = 0; corner < 4; ++corner) {
                const cJSON *point = cJSON_GetArrayItem(quad, (int)corner);
                int x, y;
                if (!cJSON_IsArray(point) || cJSON_GetArraySize(point) != 2 ||
                    !calibration_integer(cJSON_GetArrayItem(point, 0), 0, 319, &x) ||
                    !calibration_integer(cJSON_GetArrayItem(point, 1), 0, 239, &y)) return false;
                next->corner[corner] = (monitor_panel_point_t){(uint16_t)x, (uint16_t)y};
            }
            if (!monitor_panel_quad_fits(next, &profile->digits[digit])) return false;
            for (unsigned other = 0; other < bar; ++other)
                if ((profile->digit_segments[digit].present & (1U << other)) != 0 &&
                    monitor_panel_quads_overlap(next, &profile->digit_segments[digit].segment[other])) return false;
            profile->digit_segments[digit].present |= (uint8_t)(1U << bar);
        }
    }
    return true;
}

bool calibration_profile_object(const cJSON *root, int maximum,
                                 monitor_calibration_profile_t *profile, const char **reason)
{
    static const char *const keys[] = {"version", "hardware_profile", "coordinates", "geometry", "camera", "regions", "image_controls", "device_identity", "digit_segments"};
    monitor_calibration_profile_t next = {0};
    *reason = "invalid_profile";
    int version;
    const cJSON *segments = cJSON_GetObjectItemCaseSensitive(root, "digit_segments");
    if (!calibration_keys(root, keys, segments == NULL ? 8 : 9) ||
        !calibration_integer(cJSON_GetObjectItemCaseSensitive(root, "version"), 1, 1, &version)) return false;
    const cJSON *hardware = cJSON_GetObjectItemCaseSensitive(root, "hardware_profile");
    const cJSON *coordinates = cJSON_GetObjectItemCaseSensitive(root, "coordinates");
    const cJSON *geometry = cJSON_GetObjectItemCaseSensitive(root, "geometry");
    if (!cJSON_IsString(hardware) || strcmp(hardware->valuestring, MONITOR_CALIBRATION_PROFILE) != 0 ||
        !cJSON_IsString(coordinates) || strcmp(coordinates->valuestring, "native-sensor") != 0) {
        *reason = "incompatible_image_profile"; return false;
    }
    if (!cJSON_IsString(geometry) || geometry->valuestring[0] == 0 ||
        strlen(geometry->valuestring) > MONITOR_CALIBRATION_GEOMETRY_MAX) return false;
    for (const char *p = geometry->valuestring; *p != 0; ++p)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || strchr("._-/", *p) != NULL)) return false;
    strcpy(next.geometry, geometry->valuestring);
    const cJSON *identity = cJSON_GetObjectItemCaseSensitive(root, "device_identity");
    if (!cJSON_IsString(identity) || strlen(identity->valuestring) != 32) return false;
    for (unsigned i = 0; i < 32; ++i)
        if (strchr("0123456789abcdef", identity->valuestring[i]) == NULL) return false;
    strcpy(next.device_identity, identity->valuestring);
    const cJSON *context = cJSON_GetObjectItemCaseSensitive(root, "image_controls");
    if (!cJSON_IsArray(context) || cJSON_GetArraySize(context) != 5) return false;
    for (unsigned i = 0; i < 5; ++i)
        if (!calibration_integer(cJSON_GetArrayItem(context, (int)i), i < 2 ? 0 : -8,
                                  i < 2 ? 1 : 8, &next.image_controls[i])) return false;
    if (!calibration_controls(cJSON_GetObjectItemCaseSensitive(root, "camera"), maximum, &next.camera)) {
        *reason = "invalid_camera_controls"; return false;
    }
    static const char *const region_keys[] = {"digits", "status_led", "water_quality_led"};
    const cJSON *regions = cJSON_GetObjectItemCaseSensitive(root, "regions");
    if (!calibration_keys(regions, region_keys, 3)) return false;
    const cJSON *digits = cJSON_GetObjectItemCaseSensitive(regions, "digits");
    if (!cJSON_IsArray(digits) || cJSON_GetArraySize(digits) != 3) return false;
    for (unsigned i = 0; i < 3; ++i)
        if (!rectangle(cJSON_GetArrayItem(digits, (int)i), &next.digits[i])) {
            *reason = "region_out_of_bounds"; return false;
        }
    if (!rectangle(cJSON_GetObjectItemCaseSensitive(regions, "status_led"), &next.status_led) ||
        !rectangle(cJSON_GetObjectItemCaseSensitive(regions, "water_quality_led"), &next.water_quality_led)) {
        *reason = "region_out_of_bounds"; return false;
    }
    const monitor_panel_rect_t all[] = {next.digits[0], next.digits[1], next.digits[2], next.status_led, next.water_quality_led};
    for (unsigned i = 0; i < 5; ++i) for (unsigned j = i + 1; j < 5; ++j) {
        if (all[i].x < all[j].x + all[j].width && all[j].x < all[i].x + all[i].width &&
            all[i].y < all[j].y + all[j].height && all[j].y < all[i].y + all[i].height) {
            *reason = "overlapping_regions"; return false;
        }
    }
    for (unsigned i = 0; i < 2; ++i) {
        if (2 * next.digits[i].x + next.digits[i].width <=
            2 * next.digits[i + 1].x + next.digits[i + 1].width ||
            next.digits[i].y >= next.digits[i + 1].y + next.digits[i + 1].height ||
            next.digits[i + 1].y >= next.digits[i].y + next.digits[i].height) {
            *reason = "invalid_digit_reading_order"; return false;
        }
    }
    if (segments != NULL && !digit_segments(segments, &next)) {
        *reason = "invalid_segment_geometry"; return false;
    }
    *profile = next;
    *reason = "ok";
    return true;
}

bool monitor_calibration_profile_decode(const char *json, size_t length, int maximum,
                                        monitor_calibration_profile_t *profile, const char **reason)
{
    if (profile == NULL || reason == NULL) return false;
    cJSON *root = calibration_json_parse(json, length);
    *reason = "invalid_json";
    const bool valid = root != NULL && calibration_profile_object(root, maximum, profile, reason);
    cJSON_Delete(root);
    return valid;
}

static bool append(char *output, size_t capacity, size_t *used, const char *format, ...)
{
    if (*used >= capacity) return false;
    va_list arguments; va_start(arguments, format);
    const int count = vsnprintf(output + *used, capacity - *used, format, arguments);
    va_end(arguments);
    if (count < 0 || (size_t)count >= capacity - *used) return false;
    *used += (size_t)count; return true;
}

size_t monitor_calibration_profile_encode(const monitor_calibration_profile_t *p, char *output, size_t capacity)
{
    if (p == NULL || output == NULL) return 0;
    const int length = snprintf(output, capacity,
        "{\"version\":1,\"hardware_profile\":\"" MONITOR_CALIBRATION_PROFILE "\","
        "\"coordinates\":\"native-sensor\",\"geometry\":\"%s\",\"device_identity\":\"%s\","
        "\"image_controls\":[%d,%d,%d,%d,%d],\"camera\":{"
        "\"auto_exposure\":%s,\"auto_gain\":%s,\"auto_white_balance\":%s,\"exposure_code\":%d,\"gain_code\":%d},"
        "\"regions\":{\"digits\":[[%u,%u,%u,%u],[%u,%u,%u,%u],[%u,%u,%u,%u]],"
        "\"status_led\":[%u,%u,%u,%u],\"water_quality_led\":[%u,%u,%u,%u]}",
        p->geometry, p->device_identity, p->image_controls[0], p->image_controls[1], p->image_controls[2], p->image_controls[3], p->image_controls[4],
        p->camera.auto_exposure ? "true" : "false", p->camera.auto_gain ? "true" : "false",
        p->camera.auto_white_balance ? "true" : "false", p->camera.exposure_code, p->camera.gain_code,
        p->digits[0].x, p->digits[0].y, p->digits[0].width, p->digits[0].height,
        p->digits[1].x, p->digits[1].y, p->digits[1].width, p->digits[1].height,
        p->digits[2].x, p->digits[2].y, p->digits[2].width, p->digits[2].height,
        p->status_led.x, p->status_led.y, p->status_led.width, p->status_led.height,
        p->water_quality_led.x, p->water_quality_led.y, p->water_quality_led.width, p->water_quality_led.height);
    if (length < 0 || (size_t)length >= capacity) return 0;
    size_t used = (size_t)length;
    if ((p->digit_segments[0].present | p->digit_segments[1].present | p->digit_segments[2].present) != 0) {
        if (!append(output, capacity, &used, ",\"digit_segments\":[")) return 0;
        for (unsigned digit = 0; digit < 3; ++digit) {
            if (!append(output, capacity, &used, "%s[", digit == 0 ? "" : ",")) return 0;
            for (unsigned bar = 0; bar < 7; ++bar) {
                if (!append(output, capacity, &used, "%s", bar == 0 ? "" : ",")) return 0;
                if ((p->digit_segments[digit].present & (1U << bar)) == 0) {
                    if (!append(output, capacity, &used, "null")) return 0;
                } else {
                    const monitor_panel_point_t *v = p->digit_segments[digit].segment[bar].corner;
                    if (!append(output, capacity, &used, "[[%u,%u],[%u,%u],[%u,%u],[%u,%u]]",
                        v[0].x, v[0].y, v[1].x, v[1].y, v[2].x, v[2].y, v[3].x, v[3].y)) return 0;
                }
            }
            if (!append(output, capacity, &used, "]")) return 0;
        }
        if (!append(output, capacity, &used, "]")) return 0;
    }
    return append(output, capacity, &used, "}") ? used : 0;
}
