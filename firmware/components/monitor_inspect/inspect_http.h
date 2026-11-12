#pragma once
#include "inspect_service.h"
#include "monitor_settings.h"

#define INSPECT_HTTP_PATH "/api/v1/inspect"
#define INSPECT_HTTP_UPLOAD_PATH "/api/v1/ota-upload"
#define INSPECT_HTTP_BODY_MAX (INSPECT_WIRE_MAX + 1U)

/* Private native-HTTP boundary, also used by controlled host peers. Every
 * callback is synchronous, owns no camera lease, and must honor its deadline.
 * start emits headers, write copies bytes before return, read returns 0 on EOF.
 * alive checks Wi-Fi, saved pairing revision, and the handler's total deadline.
 */
typedef struct {
    const char *method, *path, *authorization, *content_type, *upload_id;
    size_t content_length;
    void *context;
    int (*read)(void *context, uint8_t *bytes, size_t capacity);
    bool (*start)(void *context, unsigned status, const char *content_type);
    bool (*write)(void *context, const uint8_t *bytes, size_t length);
    bool (*alive)(void *context);
    void (*pause)(void *context); /* Yield under upload backpressure/verification. */
} inspect_http_request_t;

typedef struct {
    inspect_packet_t packet;
    uint8_t wire[INSPECT_WIRE_MAX + 1];
} inspect_http_workspace_t;

/* One request, no allocation/storage/key generation. The native HTTPS server
 * serializes requests and supplies its fixed workspace and saved access copy.
 * false means close/abort; a complete HTTP response can also deliberately close.
 */
bool inspect_http_handle(const inspect_http_request_t *request,
                          const monitor_inspection_access_t *access,
                          inspect_http_workspace_t *workspace);
