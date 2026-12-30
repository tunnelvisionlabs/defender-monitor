#include "inspect_http.h"
#include <string.h>
#include "esp_timer.h"
#include "monitor_ota.h"

static bool authorized(const char *header, const char *token)
{
    if (header == NULL || strlen(header) != 71 || memcmp(header, "Bearer ", 7) != 0 || strlen(token) != 64) return false;
    volatile unsigned difference = 0;
    for (size_t i = 0; i < 64; ++i) difference |= (unsigned char)header[i + 7] ^ (unsigned char)token[i];
    return difference == 0;
}

static bool error_response(const inspect_http_request_t *request, unsigned status)
{
    static const uint8_t body[] = "{\"protocol\":1,\"error\":\"inspection_request_rejected\"}";
    return request->start(request->context, status, "application/json") &&
           request->write(request->context, body, sizeof(body) - 1);
}

typedef struct {
    const inspect_http_request_t *request;
    inspect_http_workspace_t *workspace;
} sink_context_t;

static bool http_sink(void *argument, uint8_t type, uint8_t operation, uint8_t status,
                       uint32_t id, const void *data, size_t length)
{
    sink_context_t *sink = argument;
    const inspect_http_request_t *request = sink->request;
    if (!request->alive(request->context) || length > INSPECT_PAYLOAD_MAX) return false;
    inspect_packet_t *packet = &sink->workspace->packet;
    packet->type = type; packet->operation = operation; packet->status = status;
    packet->request_id = id; packet->length = length;
    if (data != NULL && data != packet->payload) memcpy(packet->payload, data, length);
    uint8_t *wire = sink->workspace->wire;
    wire[0] = 0;
    const size_t encoded = inspect_encode(packet, wire + 1, sizeof(sink->workspace->wire) - 1);
    return encoded != 0 && request->write(request->context, wire, encoded + 1);
}

static bool upload(const inspect_http_request_t *request, uint32_t revision, inspect_http_workspace_t *workspace)
{
    if (request->pause == NULL || request->upload_id == NULL || strlen(request->upload_id) != 32 ||
        request->content_length < 288 || request->content_length > 3U * 1024U * 1024U)
        return error_response(request, 400);
    if (!request->alive(request->context)) return false;
    if (monitor_ota_upload_begin(request->upload_id, request->content_length, revision) != ESP_OK)
        return error_response(request, 400);
    bool ok = true;
    size_t received = 0;
    while (ok && received < request->content_length) {
        if (!request->alive(request->context)) { ok = false; break; }
        size_t capacity = request->content_length - received;
        if (capacity > INSPECT_PAYLOAD_MAX) capacity = INSPECT_PAYLOAD_MAX;
        const int count = request->read(request->context, workspace->packet.payload, capacity);
        if (count <= 0 || (size_t)count > capacity) { ok = false; break; }
        esp_err_t result;
        do {
            result = monitor_ota_upload_write(request->upload_id, workspace->packet.payload, (size_t)count, revision);
            if (result == ESP_ERR_NOT_FINISHED) request->pause(request->context);
        } while (result == ESP_ERR_NOT_FINISHED && request->alive(request->context));
        ok = result == ESP_OK;
        if (ok) received += (size_t)count;
    }
    esp_err_t result = ESP_FAIL;
    while (ok && request->alive(request->context)) {
        result = monitor_ota_upload_finish(request->upload_id, revision);
        if (result != ESP_ERR_NOT_FINISHED) break;
        request->pause(request->context);
    }
    if (!ok || result != ESP_OK || !request->alive(request->context))
        monitor_ota_upload_abort(request->upload_id, revision);
    if (!request->alive(request->context)) return false;
    const size_t length = monitor_ota_request(MONITOR_OTA_STATUS, NULL, 0,
        (char *)workspace->packet.payload, INSPECT_PAYLOAD_MAX, revision);
    return length && request->start(request->context, 200, "application/json") &&
           request->write(request->context, workspace->packet.payload, length);
}

bool inspect_http_handle(const inspect_http_request_t *request,
                          const monitor_inspection_access_t *access,
                          inspect_http_workspace_t *workspace)
{
    if (access->error != ESP_OK || access->revision == 0 ||
        access->revision != monitor_settings_access_revision()) return error_response(request, 503);
    if (!authorized(request->authorization, access->access_token)) return error_response(request, 401);
    if (strcmp(request->method, "POST") != 0 ||
        strcmp(request->content_type, "application/octet-stream") != 0) return error_response(request, 400);
    if (strcmp(request->path, INSPECT_HTTP_UPLOAD_PATH) == 0) return upload(request, access->revision, workspace);
    if (strcmp(request->path, INSPECT_HTTP_PATH) != 0) return error_response(request, 400);
    if (request->content_length == 0 || request->content_length > INSPECT_HTTP_BODY_MAX) return error_response(request, 413);
    uint8_t *body = workspace->wire;
    size_t used = 0;
    const int64_t deadline = esp_timer_get_time() + INT64_C(2000000);
    while (used < request->content_length) {
        if (!request->alive(request->context) || esp_timer_get_time() >= deadline) return false;
        const int count = request->read(request->context, body + used, request->content_length - used);
        if (count <= 0 || (size_t)count > request->content_length - used) return false;
        used += (size_t)count;
    }
    size_t start = body[0] == 0 ? 1 : 0;
    inspect_packet_t *packet = &workspace->packet;
    if (used <= start || body[used - 1] != 0 || !inspect_decode(body + start, used - start - 1, packet) ||
        packet->type != INSPECT_REQUEST || packet->status != 0 || packet->request_id == 0 ||
        !(((packet->operation == INSPECT_INFO || packet->operation == INSPECT_IMAGE ||
            packet->operation == INSPECT_OBSERVATION) && packet->length == 0) ||
          (packet->operation >= INSPECT_CAL_STATUS && packet->operation <= INSPECT_OTA_STAGE_UPLOAD)))
        return error_response(request, 400);
    const uint8_t operation = packet->operation;
    const uint32_t id = packet->request_id;
    if (!request->alive(request->context) || !request->start(request->context, 200, "application/octet-stream")) return false;
    sink_context_t sink = {request, workspace};
    if (operation >= INSPECT_OTA_STATUS && operation <= INSPECT_OTA_STAGE_UPLOAD) {
        const size_t length = monitor_ota_request(operation - INSPECT_OTA_STATUS,
            (const char *)packet->payload, packet->length, (char *)packet->payload,
            INSPECT_PAYLOAD_MAX, access->revision);
        const bool complete = http_sink(&sink, INSPECT_RESPONSE, operation, length ? INSPECT_OK : INSPECT_NOT_READY,
                                         id, packet->payload, length);
        /* The ephemeral source bearer must not remain in an idle HTTP workspace. */
        memset(workspace, 0, sizeof(*workspace));
        return complete && request->alive(request->context);
    }
    if (!monitor_ota_mutations_allowed() && operation != INSPECT_INFO && operation != INSPECT_IMAGE &&
        operation != INSPECT_OBSERVATION &&
        operation != INSPECT_CAL_STATUS && operation != INSPECT_CAL_SAVED)
        return http_sink(&sink, INSPECT_RESPONSE, operation, INSPECT_NOT_READY, id, NULL, 0);
    if (!inspect_service_calibration(operation, id, packet->payload, packet->length,
                                      http_sink, &sink, packet->payload, access->revision))
        inspect_service_respond(operation, id, http_sink, &sink, packet->payload);
    return request->alive(request->context);
}
