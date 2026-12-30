#include "inspect_http.h"
#include "fake_inspection.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    unsigned response_status, packets, data_packets, ends, http_status, reads;
    bool fail, conflict, alive, upload;
    int64_t send_delay;
    size_t bytes, body_length, body_offset;
    uint8_t pixels[MONITOR_CAMERA_FRAME_BYTES], body[INSPECT_WIRE_MAX + 1];
    char metadata[1024];
} peer_t;
static peer_t peer;
static uint8_t scratch[INSPECT_PAYLOAD_MAX], other_scratch[INSPECT_PAYLOAD_MAX];
static uint32_t little(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24; }
static bool busy_sink(void *context, uint8_t type, uint8_t operation, uint8_t status, uint32_t id, const void *data, size_t size)
{
    (void)context; (void)id; (void)data;
    assert(type == INSPECT_RESPONSE && operation == INSPECT_IMAGE && status == INSPECT_BUSY && size == 0);
    return true;
}
static void conflict_wait(void) { inspect_service_respond(INSPECT_IMAGE, 99, busy_sink, NULL, other_scratch); }
static bool collect(void *context, uint8_t type, uint8_t operation, uint8_t status, uint32_t id, const void *data, size_t length)
{
    (void)id;
    peer_t *p = context;
    assert(operation == INSPECT_IMAGE || operation == INSPECT_INFO || operation == INSPECT_OBSERVATION ||
           (operation >= INSPECT_CAL_STATUS && operation <= INSPECT_OTA_STAGE_UPLOAD));
    ++p->packets; fake_inspection_now += p->send_delay;
    if (type == INSPECT_RESPONSE) {
        p->response_status = status;
        if (length != 0) { assert(length < sizeof(p->metadata)); memcpy(p->metadata, data, length); p->metadata[length] = 0; }
    } else if (type == INSPECT_DATA) {
        assert(length > 4 && length <= 1028 && little(data) == p->bytes);
        assert(p->bytes + length - 4 <= sizeof(p->pixels));
        memcpy(p->pixels + p->bytes, (const uint8_t *)data + 4, length - 4);
        p->bytes += length - 4; ++p->data_packets;
        if (p->conflict) { p->conflict = false; conflict_wait(); }
        if (p->fail) return false;
    } else if (type == INSPECT_END) {
        assert(length == 4 && p->bytes == sizeof(p->pixels));
        assert(little(data) == inspect_crc32(p->pixels, p->bytes)); ++p->ends;
    } else assert(false);
    return true;
}
static void capture(void) { inspect_service_respond(INSPECT_IMAGE, 42, collect, &peer, scratch); }
static void verify_image(void)
{
    assert(peer.response_status == INSPECT_OK && peer.ends == 1 && peer.bytes == MONITOR_CAMERA_FRAME_BYTES);
    for (size_t i = 0; i < peer.bytes; ++i) assert(peer.pixels[i] == (uint8_t)i);
    assert(strstr(peer.metadata, "\"coordinates\":\"native-sensor\"") != NULL);
    assert(strstr(peer.metadata, "\"format\":\"rgb565-msb\"") != NULL);
}
static int read_body(void *context, uint8_t *bytes, size_t capacity)
{
    peer_t *p = context; ++p->reads;
    if (p->body_offset == p->body_length) return 0;
    const size_t count = p->body_length - p->body_offset < capacity ? p->body_length - p->body_offset : capacity;
    memcpy(bytes, p->body + p->body_offset, count); p->body_offset += count; return (int)count;
}
static bool start_http(void *context, unsigned status, const char *content_type)
{
    peer_t *p = context; p->http_status = status;
    assert(strcmp(content_type, status == 200 && !p->upload ? "application/octet-stream" : "application/json") == 0);
    return true;
}
static bool write_http(void *context, const uint8_t *bytes, size_t length)
{
    peer_t *p = context;
    if (p->http_status != 200) { assert(length < 128); return true; }
    if (p->upload) { assert(length < sizeof(p->metadata)); memcpy(p->metadata, bytes, length); p->metadata[length] = 0; return true; }
    inspect_packet_t packet;
    assert(bytes[0] == 0 && bytes[length - 1] == 0 && inspect_decode(bytes + 1, length - 2, &packet));
    return collect(context, packet.type, packet.operation, packet.status, packet.request_id, packet.payload, packet.length);
}
static bool alive(void *context) { return ((peer_t *)context)->alive; }
static void pause_http(void *context) { (void)context; fake_inspection_now += 1000; }

int main(int argc, char **argv)
{
    assert(argc == 2); const char *scenario = argv[1];
    fake_inspection_reset(); peer.alive = true;
    assert(inspect_service_init() == ESP_OK);
    if (strstr(scenario, "observation_") != NULL) {
        monitor_inspection_access_t access = {.revision=1, .error=ESP_OK};
        memset(access.access_token, 'a', 64);
        char authorization[72] = "Bearer "; memset(authorization+7, 'a', 64); authorization[71]=0;
        inspect_packet_t packet = {.type=INSPECT_REQUEST, .operation=INSPECT_OBSERVATION, .request_id=42};
        if (strcmp(scenario, "observation_payload_is_rejected") == 0) packet.length=1;
        if (strcmp(scenario, "unauthorized_observation_cannot_read_a_result") == 0) authorization[12]='b';
        peer.body[0]=0;
        peer.body_length=1+inspect_encode(&packet, peer.body+1, sizeof(peer.body)-1);
        inspect_http_workspace_t *workspace=calloc(1,sizeof(*workspace)); assert(workspace);
        inspect_http_request_t request={.method="POST", .path=INSPECT_HTTP_PATH, .authorization=authorization,
            .content_type="application/octet-stream", .content_length=peer.body_length,
            .context=&peer,.read=read_body,.start=start_http,.write=write_http,.alive=alive};
        fake_inspection_mutations_allowed=false;
        assert(inspect_http_handle(&request,&access,workspace));
        if (packet.length != 0) assert(peer.http_status==400 && peer.packets==0);
        else if (authorization[12]!='a') assert(peer.http_status==401 && peer.reads==0 && peer.packets==0);
        else {
            assert(peer.http_status==200 && peer.packets==1 && peer.response_status==INSPECT_OK);
            assert(strstr(peer.metadata,"\"validity\":\"no_source\",\"state\":\"unknown\"") != NULL);
        }
        assert(fake_inspection_calibration_calls==0 && fake_inspection_ota_calls==0);
        free(workspace); return 0;
    }
    if (strncmp(scenario, "upload_http_", 12) == 0) {
        monitor_inspection_access_t access = {.revision = 1, .error = ESP_OK};
        memset(access.access_token, 'a', 64);
        char authorization[72] = "Bearer "; memset(authorization + 7, 'a', 64); authorization[71] = 0;
        peer.upload = true; peer.body_length = 3000;
        for (size_t i = 0; i < peer.body_length; ++i) peer.body[i] = (uint8_t)i;
        inspect_http_workspace_t *workspace = calloc(1, sizeof(*workspace)); assert(workspace);
        inspect_http_request_t request = {.method="POST", .path=INSPECT_HTTP_UPLOAD_PATH, .authorization=authorization,
            .content_type="application/octet-stream", .upload_id="33333333333333333333333333333333", .content_length=peer.body_length,
            .context=&peer, .read=read_body, .start=start_http, .write=write_http, .alive=alive, .pause=pause_http};
        unsigned expected = 200;
        if (strcmp(scenario, "upload_http_authentication_precedes_body_and_claim") == 0) { authorization[12] = 'b'; expected = 401; }
        else if (strcmp(scenario, "upload_http_wrong_session_precedes_body") == 0) { fake_upload_reject = true; expected = 400; }
        else if (strcmp(scenario, "upload_http_size_bound_precedes_body") == 0) { request.content_length = 3U*1024U*1024U+1; expected = 400; }
        else if (strcmp(scenario, "upload_http_backpressure_preserves_pending_bytes") == 0) fake_upload_backpressure = true;
        else if (strcmp(scenario, "upload_http_truncated_body_aborts_stream") == 0) --peer.body_length;
        else assert(strcmp(scenario, "upload_http_delivers_exact_body_then_reports_status") == 0);
        assert(inspect_http_handle(&request, &access, workspace));
        assert(peer.http_status == expected);
        if (expected != 200) {
            assert(peer.reads == 0 && fake_upload_writes == 0 && fake_inspection_ota_calls == 0);
            if (expected == 401 || request.content_length > 3U*1024U*1024U) assert(fake_upload_begins == 0);
        } else {
            assert(fake_upload_bytes == peer.body_length && fake_inspection_ota_calls == 1);
            assert(fake_upload_aborts == (request.content_length > peer.body_length ? 1U : 0U));
            if (strstr(scenario, "backpressure")) assert(fake_upload_writes == 2);
        }
        free(workspace);
    } else if (strcmp(scenario, "snapshot_copy_survives_camera_buffer_reuse") == 0) { capture(); verify_image(); }
    else if (strcmp(scenario, "conflicting_transports_cannot_acquire_another_snapshot") == 0) {
        fake_inspection_wait_hook = conflict_wait; peer.conflict = true; capture(); verify_image();
    } else if (strcmp(scenario, "interrupted_writer_releases_snapshot_for_new_request") == 0) {
        peer.fail = true; capture(); assert(peer.ends == 0);
        memset(&peer, 0, sizeof(peer)); capture(); verify_image();
    } else if (strcmp(scenario, "slow_writer_deadline_releases_snapshot") == 0) {
        peer.send_delay = 1000000; capture(); assert(peer.ends == 0 && peer.bytes < MONITOR_CAMERA_FRAME_BYTES);
        memset(&peer, 0, sizeof(peer)); capture(); verify_image();
    } else if (strcmp(scenario, "capture_timeout_releases_pending_request") == 0) {
        fake_inspection_publish = false; capture(); assert(peer.response_status == INSPECT_TIMEOUT && peer.ends == 0);
        fake_inspection_publish = true; memset(&peer, 0, sizeof(peer)); capture(); verify_image();
    } else if (strcmp(scenario, "stale_copy_is_never_presented_as_a_current_snapshot") == 0) {
        fake_inspection_age = MONITOR_CAMERA_MAX_AGE_US + 1; capture(); assert(peer.response_status == INSPECT_NOT_READY && peer.ends == 0);
    } else if (strcmp(scenario, "malformed_source_cannot_complete_pending_snapshot") == 0) {
        fake_inspection_malformed = true; capture(); assert(peer.response_status == INSPECT_TIMEOUT && peer.ends == 0);
    } else {
        monitor_inspection_access_t access = {.revision = 1, .error = ESP_OK};
        memset(access.access_token, 'a', 64);
        char authorization[74] = "Bearer "; memset(authorization + 7, 'a', 64); authorization[71] = 0;
        inspect_packet_t packet = {.type = INSPECT_REQUEST, .operation = INSPECT_IMAGE, .request_id = 42};
        const bool startup_blocked = strcmp(scenario, "pending_boot_rejects_calibration_mutation") == 0;
        const bool calibration = strstr(scenario, "calibration_payload") != NULL || startup_blocked;
        const bool ota = strstr(scenario, "ota_payload") != NULL;
        if (calibration) {
            packet.operation = INSPECT_CAL_APPLY; packet.length = 100;
            memset(packet.payload, 'x', packet.length);
        }
        if (ota) {
            packet.operation = strstr(scenario, "activate_ota_payload") ? INSPECT_OTA_ACTIVATE : INSPECT_OTA_STAGE; packet.length = 100;
            memset(packet.payload, 'x', packet.length);
        }
        peer.body[0] = 0;
        peer.body_length = inspect_encode(&packet, peer.body + 1, sizeof(peer.body) - 1) + 1;
        inspect_http_request_t request = {.method = "POST", .path = INSPECT_HTTP_PATH,
            .authorization = authorization, .content_type = "application/octet-stream", .content_length = peer.body_length,
            .context = &peer, .read = read_body, .start = start_http, .write = write_http, .alive = alive};
        inspect_http_workspace_t *workspace = calloc(1, sizeof(*workspace)); assert(workspace != NULL);
        unsigned expected = 200;
        if (startup_blocked) {
            fake_inspection_mutations_allowed = false;
            assert(inspect_http_handle(&request, &access, workspace));
            assert(peer.http_status == 200 && peer.response_status == INSPECT_NOT_READY);
            assert(fake_inspection_calibration_calls == 0 && fake_inspection_ota_calls == 0);
            free(workspace); return 0;
        }
        if (strcmp(scenario, "pending_boot_keeps_read_only_inspection_available") == 0) {
            fake_inspection_mutations_allowed = false;
            assert(inspect_http_handle(&request, &access, workspace)); verify_image();
            assert(fake_inspection_calibration_calls == 0 && fake_inspection_ota_calls == 0);
            free(workspace); return 0;
        }
        if (strcmp(scenario, "authorized_http_snapshot_uses_shared_response_contract") == 0) {}
        else if (strcmp(scenario, "authorized_calibration_payload_reaches_shared_owner_path") == 0) {}
        else if (strcmp(scenario, "authorized_ota_payload_reaches_staging_owner") == 0) {}
        else if (strcmp(scenario, "authorized_activate_ota_payload_reaches_owner") == 0) {}
        else if (strcmp(scenario, "unauthorized_ota_payload_is_not_read_or_queued") == 0) { authorization[12] = 'b'; expected = 401; }
        else if (strcmp(scenario, "truncated_ota_payload_cannot_reach_owner") == 0) {
            --peer.body_length;
            assert(!inspect_http_handle(&request, &access, workspace));
            assert(fake_inspection_ota_calls == 0 && peer.packets == 0);
            free(workspace); return 0;
        }
        else if (strcmp(scenario, "unauthorized_calibration_payload_is_not_read_or_applied") == 0) { authorization[12] = 'b'; expected = 401; }
        else if (strcmp(scenario, "truncated_calibration_payload_cannot_reach_owner") == 0) {
            --peer.body_length;
            assert(!inspect_http_handle(&request, &access, workspace));
            assert(fake_inspection_calibration_calls == 0 && peer.packets == 0);
            free(workspace); puts("passed"); return 0;
        }
        else if (strcmp(scenario, "unauthorized_request_never_reads_body_or_acquires_image") == 0) { authorization[12] = 'b'; expected = 401; }
        else if (strcmp(scenario, "overlong_bearer_is_not_a_valid_token_prefix") == 0) { authorization[71] = 'a'; authorization[72] = 0; expected = 401; }
        else if (strcmp(scenario, "re_pair_invalidates_old_credentials_before_listener_restart") == 0) { fake_inspection_revision = 2; expected = 503; }
        else if (strcmp(scenario, "oversized_body_is_rejected_without_reading") == 0) { request.content_length = INSPECT_HTTP_BODY_MAX + 1; expected = 413; }
        else if (strcmp(scenario, "remote_setup_operation_is_rejected_without_mutation") == 0) {
            packet.operation = INSPECT_SETTINGS_COMMIT;
            peer.body_length = inspect_encode(&packet, peer.body + 1, sizeof(peer.body) - 1) + 1;
            request.content_length = peer.body_length; expected = 400;
        } else if (strcmp(scenario, "truncated_http_body_cannot_start_a_snapshot") == 0) {
            --peer.body_length; assert(!inspect_http_handle(&request, &access, workspace)); assert(peer.packets == 0); free(workspace); puts("passed"); return 0;
        } else if (strcmp(scenario, "lost_connection_before_request_cannot_acquire_a_snapshot") == 0) {
            peer.alive = false; assert(!inspect_http_handle(&request, &access, workspace)); assert(peer.packets == 0); free(workspace); puts("passed"); return 0;
        } else { fprintf(stderr, "Unknown scenario: %s\n", scenario); return 2; }
        assert(inspect_http_handle(&request, &access, workspace)); assert(peer.http_status == expected);
        if (expected == 200 && calibration) {
            assert(fake_inspection_calibration_calls == 1 && fake_inspection_calibration_length == 100);
            for (size_t i = 0; i < 100; ++i) assert(fake_inspection_calibration_input[i] == 'x');
            assert(peer.packets == 1 && peer.ends == 0 && peer.response_status == INSPECT_OK);
        } else if (expected == 200 && ota) {
            assert(fake_inspection_ota_calls == 1 && peer.packets == 1 && peer.response_status == INSPECT_OK);
            for (size_t i = 0; i < 100; ++i) assert(fake_inspection_calibration_input[i] == 'x');
        } else if (expected == 200) verify_image();
        else { assert(peer.packets == 0); if (expected != 400) assert(peer.reads == 0); }
        if (expected != 200) assert(fake_inspection_calibration_calls == 0);
        if (expected != 200) assert(fake_inspection_ota_calls == 0);
        free(workspace);
    }
    puts("passed"); return 0;
}
