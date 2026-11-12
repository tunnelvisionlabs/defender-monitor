#include "inspect_https.h"
#include "inspect_http.h"
#include "monitor_wifi.h"
#include "monitor_ota.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs.h"

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static const char *s_state = "not_started";
static esp_err_t s_error;
static uint32_t s_revision, s_requests, s_rejected;
static int s_session_fd = -1;
static int64_t s_session_started;
static bool s_handler_active;
static int64_t s_handler_deadline;
static monitor_inspection_access_t *s_access, *s_pending;
static inspect_http_workspace_t *s_workspace;

static void set_state(const char *state, esp_err_t error, uint32_t revision)
{
    portENTER_CRITICAL(&s_lock);
    s_state = state; s_error = error; s_revision = revision;
    portEXIT_CRITICAL(&s_lock);
}

size_t inspect_https_status(char *output, size_t capacity)
{
    portENTER_CRITICAL(&s_lock);
    const char *state = s_state;
    const esp_err_t error = s_error;
    const uint32_t revision = s_revision, requests = s_requests, rejected = s_rejected;
    const bool session = s_session_fd >= 0;
    portEXIT_CRITICAL(&s_lock);
    const int length = snprintf(output, capacity,
        "{\"state\":\"%s\",\"error\":%d,\"pairing_revision\":%" PRIu32
        ",\"requests\":%" PRIu32 ",\"rejected\":%" PRIu32
        ",\"active_session\":%s,\"max_sessions\":1,\"port\":443,\"min_free_internal\":%u}",
        state, error, revision, requests, rejected, session ? "true" : "false",
        (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    return length > 0 && (size_t)length < capacity ? (size_t)length : 0;
}

static void session_event(esp_https_server_user_cb_arg_t *argument)
{
    int fd = -1;
    (void)esp_tls_get_conn_sockfd(argument->tls, &fd);
    portENTER_CRITICAL(&s_lock);
    if (argument->user_cb_state == HTTPD_SSL_USER_CB_SESS_CREATE) {
        s_session_fd = fd;
        s_session_started = esp_timer_get_time();
        s_handler_active = false;
    } else if (s_session_fd == fd) {
        s_session_fd = -1;
        s_handler_active = false;
    }
    portEXIT_CRITICAL(&s_lock);
}

typedef struct { httpd_req_t *request; int64_t deadline; bool failed; } request_context_t;
static bool request_alive(void *argument)
{
    request_context_t *context = argument;
    monitor_wifi_status_t wifi;
    monitor_wifi_get_status(&wifi);
    return !context->failed && esp_timer_get_time() < context->deadline &&
           wifi.state == MONITOR_WIFI_CONNECTED && s_access->revision == monitor_settings_access_revision();
}
static int request_read(void *argument, uint8_t *bytes, size_t capacity)
{
    request_context_t *context = argument;
    return httpd_req_recv(context->request, (char *)bytes, capacity);
}
static void request_pause(void *argument) { (void)argument; vTaskDelay(1); }
static bool request_start(void *argument, unsigned status, const char *content_type)
{
    request_context_t *context = argument;
    const char *code = status == 200 ? "200 OK" : status == 401 ? "401 Unauthorized" :
                       status == 413 ? "413 Content Too Large" : status == 503 ? "503 Service Unavailable" : "400 Bad Request";
    if (status != 200) {
        portENTER_CRITICAL(&s_lock); ++s_rejected; portEXIT_CRITICAL(&s_lock);
    }
    return httpd_resp_set_status(context->request, code) == ESP_OK &&
           httpd_resp_set_type(context->request, content_type) == ESP_OK &&
           httpd_resp_set_hdr(context->request, "Cache-Control", "no-store") == ESP_OK &&
           httpd_resp_set_hdr(context->request, "Connection", "close") == ESP_OK;
}
static bool request_write(void *argument, const uint8_t *bytes, size_t length)
{
    request_context_t *context = argument;
    if (!request_alive(argument) || httpd_resp_send_chunk(context->request, (const char *)bytes, length) != ESP_OK) {
        context->failed = true;
        return false;
    }
    return true;
}

static esp_err_t handle_request(httpd_req_t *request)
{
    portENTER_CRITICAL(&s_lock);
    ++s_requests; s_handler_active = true;
    const int64_t started = s_session_started;
    s_handler_deadline = started + INT64_C(20000000);
    portEXIT_CRITICAL(&s_lock);
    char authorization[72] = {0}, content_type[40] = {0}, upload_id[33] = {0};
    if (httpd_req_get_hdr_value_len(request, "Authorization") == 71) {
        if (httpd_req_get_hdr_value_str(request, "Authorization", authorization, sizeof(authorization)) != ESP_OK) authorization[0] = 0;
    }
    (void)httpd_req_get_hdr_value_str(request, "Content-Type", content_type, sizeof(content_type));
    const bool upload = strcmp(request->uri, INSPECT_HTTP_UPLOAD_PATH) == 0;
    if (upload && httpd_req_get_hdr_value_len(request, "X-OTA-Request") == 32 &&
        httpd_req_get_hdr_value_str(request, "X-OTA-Request", upload_id, sizeof(upload_id)) != ESP_OK) upload_id[0] = 0;
    request_context_t context = {.request = request,
        .deadline = started + (upload ? INT64_C(200000000) : INT64_C(20000000))};
    portENTER_CRITICAL(&s_lock); s_handler_deadline = context.deadline; portEXIT_CRITICAL(&s_lock);
    const inspect_http_request_t input = {
        .method = "POST", .path = request->uri, .authorization = authorization,
        .content_type = content_type, .content_length = request->content_len, .context = &context, .upload_id = upload_id,
        .read = request_read, .start = request_start, .write = request_write, .alive = request_alive, .pause = request_pause,
    };
    const bool complete = inspect_http_handle(&input, s_access, s_workspace);
    memset(authorization, 0, sizeof(authorization));
    if (!complete || httpd_resp_send_chunk(request, NULL, 0) != ESP_OK) return ESP_FAIL;
    /* One request per TLS session; do not leave an idle authenticated stream. */
    return httpd_sess_trigger_close(request->handle, httpd_req_to_sockfd(request));
}

static void https_task(void *argument)
{
    (void)argument;
    httpd_handle_t server = NULL;
    int64_t next_start = 0;
    for (;;) {
        monitor_wifi_status_t wifi;
        monitor_wifi_get_status(&wifi);
        const esp_err_t access_error = monitor_settings_get_access(s_pending);
        const int64_t now = esp_timer_get_time();
        const bool paired = access_error == ESP_OK && s_pending->error == ESP_OK && s_pending->revision != 0;
        const bool connected = wifi.state == MONITOR_WIFI_CONNECTED;
        if (server != NULL && (!connected || !paired || s_pending->revision != s_access->revision)) {
            monitor_ota_inspection_progress(false);
            set_state("reconfiguring", ESP_OK, 0);
            portENTER_CRITICAL(&s_lock); const int fd = s_session_fd; portEXIT_CRITICAL(&s_lock);
            if (fd >= 0) (void)shutdown(fd, SHUT_RDWR);
            (void)httpd_ssl_stop(server);
            server = NULL;
            memset(s_access, 0, sizeof(*s_access));
            /* Let the RTOS idle task reclaim the stopped server's stack before
             * allocating its replacement; do not overlap two server stacks. */
            next_start = esp_timer_get_time() + INT64_C(250000);
        }
        if (server == NULL) {
            if (!paired) set_state(access_error == ESP_OK && s_pending->error == ESP_ERR_NVS_NOT_FOUND ? "unpaired" : "pairing_unavailable",
                                   access_error == ESP_OK ? s_pending->error : access_error, 0);
            else if (!connected) set_state("waiting_wifi", ESP_OK, s_pending->revision);
            else if (now >= next_start) {
                *s_access = *s_pending;
                httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
                config.httpd.task_priority = 2;
                config.httpd.stack_size = 10240;
                config.httpd.max_open_sockets = 1;
                config.httpd.backlog_conn = 1;
                config.httpd.max_uri_handlers = 2;
                config.httpd.max_resp_headers = 3;
                config.httpd.max_req_hdr_len = 512;
                config.httpd.max_uri_len = 64;
                config.httpd.recv_wait_timeout = 2;
                config.httpd.send_wait_timeout = 2;
                config.tls_handshake_timeout_ms = 5000;
                config.servercert = (const uint8_t *)s_access->certificate;
                config.servercert_len = strlen(s_access->certificate) + 1;
                config.prvtkey_pem = (const uint8_t *)s_access->private_key;
                config.prvtkey_len = strlen(s_access->private_key) + 1;
                config.user_cb = session_event;
                set_state("starting", ESP_OK, s_access->revision);
                monitor_ota_inspection_progress(false);
                esp_err_t error = httpd_ssl_start(&server, &config);
                if (error == ESP_OK) {
                    const httpd_uri_t uri = {.uri = INSPECT_HTTP_PATH, .method = HTTP_POST, .handler = handle_request};
                    error = httpd_register_uri_handler(server, &uri);
                    if (error == ESP_OK) {
                        const httpd_uri_t upload_uri = {.uri = INSPECT_HTTP_UPLOAD_PATH, .method = HTTP_POST, .handler = handle_request};
                        error = httpd_register_uri_handler(server, &upload_uri);
                    }
                }
                if (error != ESP_OK) {
                    if (server != NULL) (void)httpd_ssl_stop(server);
                    server = NULL; set_state("start_failed", error, 0);
                    next_start = now + INT64_C(5000000);
                } else set_state("ready", ESP_OK, s_access->revision);
            }
        }
        /* A total post-handshake session deadline also bounds slow headers,
         * which per-read socket timeouts alone cannot bound. shutdown wakes the
         * SDK owner; that owner performs TLS/socket destruction. */
        portENTER_CRITICAL(&s_lock);
        const int fd = s_session_fd;
        const int64_t age = now - s_session_started;
        const bool active = s_handler_active;
        const int64_t handler_deadline = s_handler_deadline;
        portEXIT_CRITICAL(&s_lock);
        if (fd >= 0 && (active ? now >= handler_deadline : age >= INT64_C(3000000))) (void)shutdown(fd, SHUT_RDWR);
        /* Offline/unpaired is an explicit usable local state. A connected,
         * paired listener that cannot start must not confirm a new candidate. */
        monitor_ota_inspection_progress(server != NULL || !connected || !paired);
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

esp_err_t inspect_https_init(void)
{
    if (s_workspace != NULL) return ESP_ERR_INVALID_STATE;
    s_access = heap_caps_calloc(1, sizeof(*s_access), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_pending = heap_caps_calloc(1, sizeof(*s_pending), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_workspace = heap_caps_calloc(1, sizeof(*s_workspace), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_access == NULL || s_pending == NULL || s_workspace == NULL ||
        xTaskCreate(https_task, "inspection_net", 4096, NULL, 1, NULL) != pdPASS) {
        heap_caps_free(s_access); heap_caps_free(s_pending); heap_caps_free(s_workspace);
        s_access = s_pending = NULL; s_workspace = NULL;
        set_state("allocation_failed", ESP_ERR_NO_MEM, 0);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
