#include "magiclink_services.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/task.h"
#include "magiclink_debug.h"
#include "magiclink_dedup.h"
#include "magiclink_execution.h"
#include "magiclink_fleet.h"
#include "magiclink_protocol.h"
#include "magiclink_raw_journal.h"
#include "magiclink_rtt.h"
#include "psa/crypto.h"
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_BODY 4096
#define MAX_WS_MESSAGE 2048
#define REQUEST_CONTEXT_MAGIC 0x4d4c5251u

typedef struct {
  uint32_t magic;
  cJSON *body;
  magiclink_dedup_entry_t *entry;
} request_context_t;
typedef struct {
  esp_err_t (*handler)(httpd_req_t *);
} mutation_route_t;
static magiclink_dedup_t dedup_cache;
static portMUX_TYPE dedup_lock = portMUX_INITIALIZER_UNLOCKED;
static mutation_route_t mutation_routes[24];
static size_t mutation_route_count;

typedef struct {
  uint64_t id;
  bool hello;
  bool uart_sub;
  bool memory_sub;
  bool rtt_sub[2];
  bool pending[4];
  bool upstream_gap;
  bool heartbeat_pending;
  uint64_t created_us, last_activity_us, last_ping_us;
  uint64_t dropped[4];
  uint32_t announced[4];
  int fd;
} session_t;
typedef struct {
  uint64_t id;
  int fd;
  size_t len;
  uint64_t dropped;
  bool upstream_gap;
  unsigned source_slot;
  char source[32];
  uint8_t data[];
} send_job_t;
static session_t *sessions[4];
static portMUX_TYPE session_lock = portMUX_INITIALIZER_UNLOCKED;
static bool uart_installed;
static _Atomic bool uart_enabled;
static QueueHandle_t uart_events;
static uint32_t uart_stream = 1, uart_sequence, stream_counter = 1;
static uint64_t uart_position;
static char uart_usage[5] = "log";
typedef struct {
  uint32_t id, address, length;
} sample_range_t;
typedef struct {
  bool active;
  uint64_t owner;
  uint32_t id, epoch, period, count, stream;
  sample_range_t ranges[32];
} sampler_t;
static sampler_t sampler;
static uint32_t sampler_serial, memory_sequence;
static TaskHandle_t sampler_task_handle, flash_watch_handle, heartbeat_handle;
static TaskHandle_t rtt_task_handle;
typedef struct {
  bool enabled, bound, fixed_invalidated, wait_running;
  uint32_t fixed_cb, search_start, search_end, period, epoch, revision, mask, selected_mask;
  uint32_t stream[2], sequence[2];
  uint64_t position[2];
  char usage[2][5];
  const char *state;
} rtt_service_t;
static rtt_service_t rtt_service = {.period = 10000, .usage = {"log", "data"}, .state = "disabled"};
static uint8_t rtt_received[2][1024];
static size_t rtt_received_length[2];
static bool rtt_received_overflow[2];
typedef struct {
  uint32_t id, address, length;
  uint8_t hash[32];
} flash_segment_t;
typedef struct {
  bool active, uploading, started;
  uint64_t owner, last_data_us;
  uint32_t id, epoch, count, next, erased_count, progress, flash_base, flash_size;
  uint32_t erased[32];
  flash_segment_t segments[32];
  magiclink_raw_journal_t uploads;
  char state[16], error[32];
} flash_job_t;
static flash_job_t flash_job;
static uint32_t flash_serial;
typedef struct {
  httpd_req_t *req;
  uint32_t job_id, segment_id;
} upload_args_t;
static httpd_handle_t server;
static magiclink_network_ops_t network;
static uint64_t serial;
static uint64_t boot;

static void broadcast_event(const char *event, uint32_t stream, const char *reason);
static void broadcast_event_source(const char *event, uint32_t stream, const char *reason, const char *source);
static bool control(httpd_req_t *req);
static bool parse_address(const cJSON *j, uint32_t *value);
static void rtt_unbind(const char *state, const char *reason);
static void rtt_unbind_revision(const char *state, const char *reason, uint32_t revision);
static void session_free(void *p) {
  session_t *s = p;
  if (!s)
    return;
  char connection[17];
  snprintf(connection, sizeof(connection), "%016" PRIx64, s->id);
  portENTER_CRITICAL(&dedup_lock);
  magiclink_dedup_close(&dedup_cache, connection);
  portEXIT_CRITICAL(&dedup_lock);
  portENTER_CRITICAL(&session_lock);
  for (int i = 0; i < 4; i++)
    if (sessions[i] == s)
      sessions[i] = NULL;
  bool stopped = sampler.active && sampler.owner == s->id;
  uint32_t stream = sampler.stream;
  if (stopped) {
    sampler.active = false;
    for (int i = 0; i < 4; i++)
      if (sessions[i])
        sessions[i]->memory_sub = false;
  }
  portEXIT_CRITICAL(&session_lock);
  if (stopped) {
    broadcast_event("stream.ended", stream, "control_lost");
    broadcast_event("sampler.state", stream, "stopped");
  }
  if (s->hello) {
    magiclink_debug_control_release(MAGICLINK_OWNER_WS, s->id);
    if (sampler_task_handle) xTaskNotifyGive(sampler_task_handle);
  }
  free(s);
}
static esp_err_t json_reply(httpd_req_t *req, const char *status, cJSON *json) {
  char *text = cJSON_PrintUnformatted(json);
  cJSON_Delete(json);
  if (!text)
    return ESP_ERR_NO_MEM;
  request_context_t *context = req->user_ctx;
  if (context && context->magic == REQUEST_CONTEXT_MAGIC && context->entry) {
    if (strlen(text) > MAGICLINK_DEDUP_RESPONSE_MAX) {
      free(text);
      text = strdup("{\"error\":{\"code\":\"result_too_large\",\"message\":\"Operation completed; query resource "
                    "state\",\"details\":{\"executed\":true}}}");
      status = "503 Service Unavailable";
      if (!text)
        return ESP_ERR_NO_MEM;
    }
    portENTER_CRITICAL(&dedup_lock);
    magiclink_dedup_complete(context->entry, atoi(status), text, strlen(text), esp_timer_get_time() / 1000);
    portEXIT_CRITICAL(&dedup_lock);
    context->entry = NULL;
  }
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, "application/json");
  esp_err_t e = httpd_resp_send(req, text, HTTPD_RESP_USE_STRLEN);
  free(text);
  return e;
}
static esp_err_t error(httpd_req_t *req, const char *status, const char *code, const char *message) {
  cJSON *root = cJSON_CreateObject(), *item = cJSON_AddObjectToObject(root, "error");
  cJSON_AddStringToObject(item, "code", code);
  cJSON_AddStringToObject(item, "message", message);
  cJSON_AddItemToObject(item, "details", cJSON_CreateObject());
  return json_reply(req, status, root);
}
static cJSON *read_json(httpd_req_t *req) {
  request_context_t *context = req->user_ctx;
  if (context && context->magic == REQUEST_CONTEXT_MAGIC && context->body)
    return cJSON_Duplicate(context->body, true);
  if (req->content_len <= 0 || req->content_len > MAX_BODY)
    return NULL;
  char *buf = malloc(req->content_len + 1);
  if (!buf)
    return NULL;
  size_t got = 0;
  while (got < req->content_len) {
    int n = httpd_req_recv(req, buf + got, req->content_len - got);
    if (n <= 0) {
      free(buf);
      return NULL;
    }
    got += n;
  }
  buf[got] = 0;
  cJSON *body = cJSON_ParseWithLengthOpts(buf, got + 1, NULL, true);
  free(buf);
  return body;
}
static const char *http_status(int status) {
  switch (status) {
  case 200:
    return "200 OK";
  case 201:
    return "201 Created";
  case 202:
    return "202 Accepted";
  case 400:
    return "400 Bad Request";
  case 404:
    return "404 Not Found";
  case 409:
    return "409 Conflict";
  case 413:
    return "413 Content Too Large";
  case 422:
    return "422 Unprocessable Entity";
  case 429:
    return "429 Too Many Requests";
  default:
    return "503 Service Unavailable";
  }
}
static bool request_digest(httpd_req_t *req, const void *body, size_t length, uint8_t digest[32]) {
  uint8_t prefix[12];
  ml_put32(prefix, req->method);
  ml_put32(prefix + 4, strlen(req->uri));
  ml_put32(prefix + 8, length);
  psa_hash_operation_t hash = PSA_HASH_OPERATION_INIT;
  size_t actual = 0;
  bool ok = psa_crypto_init() == PSA_SUCCESS && psa_hash_setup(&hash, PSA_ALG_SHA_256) == PSA_SUCCESS &&
            psa_hash_update(&hash, prefix, sizeof(prefix)) == PSA_SUCCESS &&
            psa_hash_update(&hash, (const uint8_t *)req->uri, strlen(req->uri)) == PSA_SUCCESS &&
            (!length || psa_hash_update(&hash, body, length) == PSA_SUCCESS) &&
            psa_hash_finish(&hash, digest, 32, &actual) == PSA_SUCCESS && actual == 32;
  psa_hash_abort(&hash);
  return ok;
}
/* A fleet lease lets one driving team reserve a board while it flashes,
 * observes and debugs that car. If a lease is active, every control-plane
 * mutation must carry the holder token in X-MagicLink-Lease; otherwise another
 * engineer (or another AI) could silently override the car being tuned. */
static bool lease_allows(httpd_req_t *req) {
  char holder[48];
  if (!magiclink_fleet_lease_holder(holder, sizeof(holder)))
    return true;
  char supplied[48];
  if (httpd_req_get_hdr_value_str(req, "X-MagicLink-Lease", supplied, sizeof(supplied)) != ESP_OK)
    return false;
  return !strcmp(holder, supplied);
}

static esp_err_t lease_required_error(httpd_req_t *req) {
  char holder[48];
  if (!magiclink_fleet_lease_holder(holder, sizeof(holder)))
    return error(req, "409 Conflict", "lease_required", "Another client holds this board; retry with X-MagicLink-Lease");
  cJSON *root = cJSON_CreateObject(), *item = cJSON_AddObjectToObject(root, "error");
  cJSON_AddStringToObject(item, "code", "lease_required");
  cJSON_AddStringToObject(item, "message", "Another client holds this board; retry with X-MagicLink-Lease");
  cJSON *details = cJSON_AddObjectToObject(item, "details");
  cJSON_AddStringToObject(details, "holder", holder);
  return json_reply(req, "409 Conflict", root);
}

static esp_err_t mutation(httpd_req_t *req) {
  mutation_route_t *route = req->user_ctx;
  /* Remove the route pointer before calling response helpers. */
  req->user_ctx = NULL;
  if (!control(req))
    return error(req, "409 Conflict", "control_required", "A live control connection is required");
  if (!lease_allows(req))
    return lease_required_error(req);
  if (req->content_len > MAX_BODY)
    return error(req, "413 Content Too Large", "request_too_large", "JSON body exceeds limit");
  char *bytes = calloc(1, req->content_len + 1);
  if (!bytes)
    return ESP_ERR_NO_MEM;
  size_t got = 0;
  while (got < req->content_len) {
    int n = httpd_req_recv(req, bytes + got, req->content_len - got);
    if (n <= 0) {
      free(bytes);
      return error(req, "400 Bad Request", "invalid_request", "Incomplete JSON body");
    }
    got += n;
  }
  cJSON *body = got ? cJSON_ParseWithLengthOpts(bytes, got + 1, NULL, true) : cJSON_CreateObject();
  if (!cJSON_IsObject(body)) {
    free(bytes);
    cJSON_Delete(body);
    return error(req, "400 Bad Request", "invalid_request", "Expected JSON object");
  }
  char header_id[MAGICLINK_DEDUP_KEY_MAX + 1] = {0};
  size_t header_length = httpd_req_get_hdr_value_len(req, "X-MagicLink-Request");
  if (header_length &&
      (header_length > MAGICLINK_DEDUP_KEY_MAX ||
       httpd_req_get_hdr_value_str(req, "X-MagicLink-Request", header_id, sizeof(header_id)) != ESP_OK)) {
    free(bytes);
    cJSON_Delete(body);
    return error(req, "400 Bad Request", "invalid_request_id", "Invalid request ID");
  }
  const cJSON *id = cJSON_GetObjectItemCaseSensitive(body, "request_id");
  const char *key = header_id[0] ? header_id : cJSON_IsString(id) ? id->valuestring : NULL;
  if (!key || !*key || strlen(key) > MAGICLINK_DEDUP_KEY_MAX ||
      (id && (!cJSON_IsString(id) || strcmp(id->valuestring, key)))) {
    free(bytes);
    cJSON_Delete(body);
    return error(req, "400 Bad Request", "invalid_request_id", "A matching request ID is required");
  }
  uint8_t digest[32];
  bool hashed = request_digest(req, bytes, got, digest);
  free(bytes);
  if (!hashed) {
    cJSON_Delete(body);
    return error(req, "503 Service Unavailable", "hash_error", "Cannot fingerprint request");
  }
  char connection[17];
  char connection_header[17];
  httpd_req_get_hdr_value_str(req, "X-MagicLink-Connection", connection_header, sizeof(connection_header));
  snprintf(connection, sizeof(connection), "%016" PRIx64, strtoull(connection_header, NULL, 16));
  magiclink_dedup_entry_t *entry;
  char replay[MAGICLINK_DEDUP_RESPONSE_MAX];
  size_t replay_length = 0;
  int replay_status = 0;
  portENTER_CRITICAL(&dedup_lock);
  magiclink_dedup_result_t result =
      magiclink_dedup_reserve(&dedup_cache, connection, key, digest, esp_timer_get_time() / 1000, &entry);
  if (result == MAGICLINK_DEDUP_REPLAY) {
    replay_length = entry->response_len;
    replay_status = entry->status;
    memcpy(replay, entry->response, replay_length);
  }
  portEXIT_CRITICAL(&dedup_lock);
  if (result != MAGICLINK_DEDUP_NEW) {
    cJSON_Delete(body);
    if (result == MAGICLINK_DEDUP_REPLAY) {
      if (!control(req))
        return error(req, "409 Conflict", "control_required", "Control connection is no longer active");
      httpd_resp_set_status(req, http_status(replay_status));
      httpd_resp_set_type(req, "application/json");
      httpd_resp_set_hdr(req, "X-MagicLink-Replayed", "true");
      return httpd_resp_send(req, replay, replay_length);
    }
    if (result == MAGICLINK_DEDUP_FULL)
      return error(req, "429 Too Many Requests", "request_cache_full", "Dedup window is full; no operation executed");
    return error(req, "409 Conflict",
                 result == MAGICLINK_DEDUP_IN_FLIGHT ? "request_in_progress" : "request_id_conflict",
                 "Request ID already reserved; no operation executed");
  }
  request_context_t context = {.magic = REQUEST_CONTEXT_MAGIC, .body = body, .entry = entry};
  req->user_ctx = &context;
  esp_err_t executed =
      !control(req) ? error(req, "409 Conflict", "control_required", "Control was lost") : route->handler(req);
  if (context.entry) {
    const char terminal[] = "{\"error\":{\"code\":\"result_unavailable\",\"message\":\"Query device state before "
                            "retrying\",\"details\":{\"executed\":true}}}";
    portENTER_CRITICAL(&dedup_lock);
    magiclink_dedup_complete(context.entry, 503, terminal, sizeof(terminal) - 1, esp_timer_get_time() / 1000);
    portEXIT_CRITICAL(&dedup_lock);
  }
  req->user_ctx = NULL;
  cJSON_Delete(body);
  return executed;
}
static bool flash_active(void) {
  portENTER_CRITICAL(&session_lock);
  bool active = flash_job.active;
  portEXIT_CRITICAL(&session_lock);
  return active || magiclink_debug_maintenance_active();
}
static bool control(httpd_req_t *req) {
  if (magiclink_debug_maintenance_active()) return false;
  char id[32];
  if (httpd_req_get_hdr_value_str(req, "X-MagicLink-Connection", id, sizeof(id)) != ESP_OK)
    return false;
  if (strlen(id) != 16)
    return false;
  for (unsigned i = 0; i < 16; i++)
    if (!((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f') || (id[i] >= 'A' && id[i] <= 'F')))
      return false;
  char *end;
  uint64_t value = strtoull(id, &end, 16);
  return !*end && value && magiclink_debug_control_is_owner(MAGICLINK_OWNER_WS, value);
}
static esp_err_t ws_send(httpd_req_t *req, cJSON *json) {
  char *text = cJSON_PrintUnformatted(json);
  cJSON_Delete(json);
  if (!text)
    return ESP_ERR_NO_MEM;
  httpd_ws_frame_t frame = {.type = HTTPD_WS_TYPE_TEXT, .payload = (uint8_t *)text, .len = strlen(text)};
  esp_err_t e = httpd_ws_send_frame(req, &frame);
  free(text);
  return e;
}
static esp_err_t ws_fail(httpd_req_t *req, const char *code, bool close) {
  cJSON *o = cJSON_CreateObject();
  cJSON_AddStringToObject(o, "op", "error");
  cJSON *e = cJSON_AddObjectToObject(o, "error");
  cJSON_AddStringToObject(e, "code", code);
  esp_err_t r = ws_send(req, o);
  if (close)
    httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));
  return r;
}
static esp_err_t stream(httpd_req_t *req) {
  int fd = httpd_req_to_sockfd(req);
  session_t *s = httpd_sess_get_ctx(req->handle, fd);
  /* IDF 6 completes the upgrade without invoking the GET handler. Create
   * session state lazily when the first WebSocket frame arrives. */
  if (!s) {
    s = calloc(1, sizeof(*s));
    if (!s)
      return ESP_ERR_NO_MEM;
    s->fd = fd;
    s->id = ++serial ^ boot;
    if (!s->id)
      s->id = ++serial ^ boot;
    s->created_us = s->last_activity_us = s->last_ping_us = esp_timer_get_time();
    bool added = false;
    portENTER_CRITICAL(&session_lock);
    for (int i = 0; i < 4; i++)
      if (!sessions[i]) {
        sessions[i] = s;
        added = true;
        break;
      }
    portEXIT_CRITICAL(&session_lock);
    if (!added) {
      free(s);
      httpd_sess_trigger_close(req->handle, fd);
      return ESP_FAIL;
    }
    httpd_sess_set_ctx(req->handle, fd, s, session_free);
    if (req->method == HTTP_GET)
      return ESP_OK;
  }
  if (!s)
    return ESP_FAIL;
  httpd_ws_frame_t f = {0};
  esp_err_t e = httpd_ws_recv_frame(req, &f, 0);
  if (e != ESP_OK)
    return e;
  if (f.type == HTTPD_WS_TYPE_CLOSE || f.type == HTTPD_WS_TYPE_PING || f.type == HTTPD_WS_TYPE_PONG) {
    if (f.len > 125)
      return ESP_FAIL;
    uint8_t control_data[125];
    f.payload = control_data;
    /* The header read already consumes an empty control frame. In IDF,
     * another recv with len == 0 would parse the next frame header. */
    e = f.len ? httpd_ws_recv_frame(req, &f, sizeof(control_data)) : ESP_OK;
    if (e != ESP_OK)
      return e;
    portENTER_CRITICAL(&session_lock);
    s->last_activity_us = esp_timer_get_time();
    portEXIT_CRITICAL(&session_lock);
    if (f.type == HTTPD_WS_TYPE_PING) {
      f.type = HTTPD_WS_TYPE_PONG;
      return httpd_ws_send_frame(req, &f);
    }
    if (f.type == HTTPD_WS_TYPE_CLOSE) {
      f.len = 0;
      e = httpd_ws_send_frame(req, &f);
      httpd_sess_trigger_close(req->handle, fd);
      return e;
    }
    return ESP_OK;
  }
  if (f.type != HTTPD_WS_TYPE_TEXT || f.len > MAX_WS_MESSAGE)
    return ws_fail(req, "invalid_message", true);
  uint8_t *data = calloc(1, f.len + 1);
  if (!data)
    return ESP_ERR_NO_MEM;
  f.payload = data;
  e = f.len ? httpd_ws_recv_frame(req, &f, f.len) : ESP_OK;
  if (e == ESP_OK) {
    portENTER_CRITICAL(&session_lock);
    s->last_activity_us = esp_timer_get_time();
    portEXIT_CRITICAL(&session_lock);
  }
  cJSON *body = e == ESP_OK ? cJSON_ParseWithLength((char *)data, f.len) : NULL;
  free(data);
  cJSON *op = cJSON_GetObjectItemCaseSensitive(body, "op");
  if (!cJSON_IsString(op)) {
    cJSON_Delete(body);
    return ws_fail(req, "invalid_message", true);
  }
  if (!s->hello) {
    cJSON *version = cJSON_GetObjectItemCaseSensitive(body, "version");
    bool valid = !strcmp(op->valuestring, "hello") && cJSON_IsNumber(version) && version->valuedouble == 1;
    if (!valid) {
      cJSON_Delete(body);
      return ws_fail(req, "invalid_hello", true);
    }
    if (flash_active() || magiclink_debug_control_acquire(MAGICLINK_OWNER_WS, s->id) != ESP_OK) {
      cJSON_Delete(body);
      return ws_fail(req, "connection_busy", true);
    }
    portENTER_CRITICAL(&session_lock);
    s->hello = true;
    portEXIT_CRITICAL(&session_lock);
    char id[17];
    snprintf(id, sizeof(id), "%016" PRIx64, s->id);
    cJSON *out = cJSON_CreateObject();
    cJSON_AddStringToObject(out, "op", "hello");
    cJSON_AddNumberToObject(out, "version", 1);
    cJSON_AddStringToObject(out, "connection_id", id);
    cJSON_Delete(body);
    return ws_send(req, out);
  }
  if (!strcmp(op->valuestring, "subscribe")) {
    cJSON *sources = cJSON_GetObjectItemCaseSensitive(body, "sources");
    cJSON *request = cJSON_GetObjectItemCaseSensitive(body, "request_id");
    sampler_t current_sampler;
    rtt_service_t current_rtt;
    portENTER_CRITICAL(&session_lock);
    current_sampler = sampler;
    current_rtt = rtt_service;
    portEXIT_CRITICAL(&session_lock);
    char memory_source[32];
    snprintf(memory_source, sizeof(memory_source), "memory/%" PRIu32, current_sampler.id);
    if (!cJSON_IsArray(sources) || cJSON_GetArraySize(sources) < 1 || cJSON_GetArraySize(sources) > 4) {
      cJSON_Delete(body);
      return ws_fail(req, "invalid_message", false);
    }
    bool is_uart = false, is_memory = false, is_rtt[2] = {false, false};
    cJSON *source;
    cJSON_ArrayForEach(source, sources) {
      if (!cJSON_IsString(source)) {
        cJSON_Delete(body);
        return ws_fail(req, "invalid_message", false);
      }
      if (!strcmp(source->valuestring, "uart/0/rx") && uart_enabled && !is_uart)
        is_uart = true;
      else if (!strcmp(source->valuestring, memory_source) && current_sampler.active && !is_memory)
        is_memory = true;
      else if (!strcmp(source->valuestring, "rtt/up/0") && current_rtt.enabled && (current_rtt.selected_mask & 1u) &&
               !is_rtt[0] &&
               (current_rtt.bound || !strcmp(current_rtt.state, "searching") || !strcmp(current_rtt.state, "idle") ||
                !strcmp(current_rtt.state, "recovering")))
        is_rtt[0] = true;
      else if (!strcmp(source->valuestring, "rtt/up/1") && current_rtt.enabled && (current_rtt.selected_mask & 2u) &&
               !is_rtt[1] &&
               (current_rtt.bound || !strcmp(current_rtt.state, "searching") || !strcmp(current_rtt.state, "idle") ||
                !strcmp(current_rtt.state, "recovering")))
        is_rtt[1] = true;
      else {
        cJSON_Delete(body);
        return ws_fail(req, "source_unavailable", false);
      }
    }
    portENTER_CRITICAL(&session_lock);
    bool still_valid =
        (!is_memory || (sampler.active && sampler.id == current_sampler.id)) &&
        (!(is_rtt[0] || is_rtt[1]) || (rtt_service.enabled && rtt_service.revision == current_rtt.revision));
    if (still_valid && is_uart)
      s->uart_sub = true;
    if (still_valid && is_memory)
      s->memory_sub = true;
    if (still_valid)
      for (unsigned i = 0; i < 2; ++i)
        if (is_rtt[i])
          s->rtt_sub[i] = true;
    portEXIT_CRITICAL(&session_lock);
    if (!still_valid) {
      cJSON_Delete(body);
      return ws_fail(req, "source_unavailable", false);
    }
    cJSON *out = cJSON_CreateObject();
    cJSON_AddStringToObject(out, "op", "subscribed");
    if (cJSON_IsString(request))
      cJSON_AddStringToObject(out, "request_id", request->valuestring);
    cJSON *streams = cJSON_AddArrayToObject(out, "streams");
    cJSON_ArrayForEach(source, sources) {
      cJSON *entry = cJSON_CreateObject();
      cJSON_AddStringToObject(entry, "source", source->valuestring);
      uint32_t stream_id = !strcmp(source->valuestring, "uart/0/rx")  ? uart_stream
                           : !strcmp(source->valuestring, "rtt/up/0") ? current_rtt.stream[0]
                           : !strcmp(source->valuestring, "rtt/up/1") ? current_rtt.stream[1]
                                                                      : current_sampler.stream;
      cJSON_AddNumberToObject(entry, "stream_id", stream_id);
      cJSON_AddItemToArray(streams, entry);
    }
    cJSON_Delete(body);
    return ws_send(req, out);
  }
  if (!strcmp(op->valuestring, "unsubscribe")) {
    cJSON *sources = cJSON_GetObjectItemCaseSensitive(body, "sources"),
          *request = cJSON_GetObjectItemCaseSensitive(body, "request_id");
    if (!cJSON_IsArray(sources) || !cJSON_GetArraySize(sources)) {
      cJSON_Delete(body);
      return ws_fail(req, "invalid_message", false);
    }
    bool uart = false, memory = false, rtt[2] = {false, false};
    cJSON *source;
    char mem[32];
    portENTER_CRITICAL(&session_lock);
    uint32_t sampler_id = sampler.id;
    portEXIT_CRITICAL(&session_lock);
    snprintf(mem, sizeof(mem), "memory/%" PRIu32, sampler_id);
    cJSON_ArrayForEach(source, sources) {
      if (!cJSON_IsString(source)) {
        cJSON_Delete(body);
        return ws_fail(req, "invalid_message", false);
      }
      if (!strcmp(source->valuestring, "uart/0/rx"))
        uart = true;
      else if (!strcmp(source->valuestring, mem))
        memory = true;
      else if (!strcmp(source->valuestring, "rtt/up/0"))
        rtt[0] = true;
      else if (!strcmp(source->valuestring, "rtt/up/1"))
        rtt[1] = true;
      else {
        cJSON_Delete(body);
        return ws_fail(req, "source_unavailable", false);
      }
    }
    portENTER_CRITICAL(&session_lock);
    if (uart) {
      s->uart_sub = false;
      s->dropped[0] = 0;
      s->upstream_gap = false;
    }
    if (memory) {
      s->memory_sub = false;
      s->dropped[1] = 0;
    }
    for (unsigned i = 0; i < 2; ++i)
      if (rtt[i]) {
        s->rtt_sub[i] = false;
        s->dropped[i + 2] = 0;
      }
    portEXIT_CRITICAL(&session_lock);
    cJSON *out = cJSON_CreateObject();
    cJSON_AddStringToObject(out, "op", "unsubscribed");
    if (cJSON_IsString(request))
      cJSON_AddStringToObject(out, "request_id", request->valuestring);
    cJSON_Delete(body);
    return ws_send(req, out);
  }
  cJSON_Delete(body);
  return ws_fail(req, "invalid_operation", false);
}
static esp_err_t capabilities(httpd_req_t *req) {
  cJSON *o = cJSON_CreateObject();
  cJSON_AddNumberToObject(o, "api_version", 1);
  cJSON_AddBoolToObject(o, "ota_available", true);
  cJSON_AddNumberToObject(o, "stream_version", 1);
  cJSON_AddBoolToObject(o, "debug_backend_available", magiclink_debug_status().backend_available);
  cJSON_AddNumberToObject(o, "min_sampler_period_us", 1000);
  cJSON_AddNumberToObject(o, "max_connections", 1);
  cJSON_AddBoolToObject(o, "exclusive_connection", true);
  cJSON_AddNumberToObject(o, "max_sampler_ranges", 32);
  cJSON_AddNumberToObject(o, "max_sampler_bytes", 1024);
  cJSON_AddNumberToObject(o, "flash_buffer_bytes", 4096);
  cJSON_AddNumberToObject(o, "flash_program_unit", 1024);
  cJSON_AddBoolToObject(o, "rtt_available", magiclink_debug_status().backend_available);
  cJSON_AddNumberToObject(o, "max_rtt_channels", 2);
  cJSON_AddNumberToObject(o, "dedup_slots", MAGICLINK_DEDUP_SLOTS);
  cJSON_AddNumberToObject(o, "dedup_window_ms", MAGICLINK_DEDUP_WINDOW_MS);
  cJSON_AddNumberToObject(o, "dedup_response_bytes", MAGICLINK_DEDUP_RESPONSE_MAX);
  return json_reply(req, "200 OK", o);
}
static esp_err_t status(httpd_req_t *req) {
  cJSON *o = cJSON_CreateObject();
  char id[17];
  snprintf(id, sizeof(id), "%016" PRIx64, boot);
  cJSON_AddStringToObject(o, "boot_id", id);
  magiclink_debug_status_t debug = magiclink_debug_status();
  cJSON_AddStringToObject(o, "target_state",
                          !debug.backend_available ? "unavailable"
                          : debug.target_connected ? "connected"
                                                   : "disconnected");
  cJSON_AddNumberToObject(o, "http_core", xPortGetCoreID());
  cJSON_AddBoolToObject(o, "maintenance", magiclink_debug_maintenance_active());
  cJSON_AddBoolToObject(o, "backend_available", debug.backend_available);
  cJSON_AddNumberToObject(o, "target_epoch", debug.target_epoch);
  cJSON_AddStringToObject(o, "controller",
                          debug.owner == MAGICLINK_OWNER_WS    ? "websocket"
                          : debug.owner == MAGICLINK_OWNER_GDB ? "gdb"
                                                               : "none");
  magiclink_fleet_status_json(o);
  return json_reply(req, "200 OK", o);
}
/* GET /api/v1/fleet — fleet list + self identity for a PC/AI to pick a car. */
static esp_err_t fleet_get(httpd_req_t *req) {
  cJSON *o = cJSON_CreateObject();
  if (!o)
    return ESP_ERR_NO_MEM;
  magiclink_fleet_list_json(o);
  return json_reply(req, "200 OK", o);
}

/* PUT /api/v1/fleet/identity {"car":"A123"} — persistent car label. */
static esp_err_t fleet_identity(httpd_req_t *req) {
  if (!control(req))
    return error(req, "409 Conflict", "control_required", "A live control connection is required");
  cJSON *body = read_json(req);
  if (!body)
    return error(req, "400 Bad Request", "invalid_request", "Invalid JSON");
  const cJSON *car = cJSON_GetObjectItemCaseSensitive(body, "car");
  if (!car || !cJSON_IsString(car)) {
    cJSON_Delete(body);
    return error(req, "400 Bad Request", "invalid_request", "Expected {\"car\":\"name\"}");
  }
  char label[MAGICLINK_FLEET_LABEL_MAX + 1];
  snprintf(label, sizeof(label), "%s", car->valuestring);
  cJSON_Delete(body);
  esp_err_t e = magiclink_fleet_set_label(label);
  if (e != ESP_OK)
    return error(req, "500 Internal Server Error", "identity_save_failed", "Cannot persist car label");
  cJSON *o = cJSON_CreateObject();
  cJSON_AddStringToObject(o, "car", label);
  return json_reply(req, "200 OK", o);
}

/* POST /api/v1/fleet/lease {"owner":"tuner-1","seconds":60} — reserve this
 * board while a client flashes/observes so two people do not fight over a car. */
static esp_err_t fleet_lease(httpd_req_t *req) {
  if (!control(req))
    return error(req, "409 Conflict", "control_required", "A live control connection is required");
  cJSON *body = read_json(req);
  if (!body)
    return error(req, "400 Bad Request", "invalid_request", "Invalid JSON");
  const cJSON *owner = cJSON_GetObjectItemCaseSensitive(body, "owner");
  const cJSON *seconds = cJSON_GetObjectItemCaseSensitive(body, "seconds");
  if (!owner || !cJSON_IsString(owner) || !owner->valuestring[0]) {
    cJSON_Delete(body);
    return error(req, "400 Bad Request", "invalid_request", "Expected {\"owner\":\"token\"}");
  }
  unsigned secs = (seconds && cJSON_IsNumber(seconds) && seconds->valuedouble > 0) ? (unsigned)seconds->valuedouble : 60;
  cJSON *result = NULL;
  esp_err_t e = magiclink_fleet_lease(owner->valuestring, secs, &result);
  cJSON_Delete(body);
  if (e == ESP_ERR_INVALID_STATE)
    return json_reply(req, "409 Conflict", result);
  if (e != ESP_OK) {
    cJSON_Delete(result);
    return error(req, "400 Bad Request", "invalid_request", "Invalid lease request");
  }
  return json_reply(req, "200 OK", result);
}

/* Release a lease: DELETE /api/v1/fleet/lease {"owner":"tuner-1"} */
static esp_err_t fleet_release(httpd_req_t *req) {
  if (!control(req))
    return error(req, "409 Conflict", "control_required", "A live control connection is required");
  cJSON *body = read_json(req);
  if (!body) {
    /* allow owner via query ?owner= too, since DELETE bodies are awkward in some clients */
    char owner_q[48] = {0};
    size_t qlen = httpd_req_get_url_query_len(req) + 1;
    if (qlen > 1) {
      char *query = calloc(1, qlen + 1);
      if (query && httpd_req_get_url_query_str(req, query, qlen + 1) == ESP_OK &&
          httpd_query_key_value(query, "owner", owner_q, sizeof(owner_q)) == ESP_OK && owner_q[0]) {
        cJSON *result = NULL;
        esp_err_t e = magiclink_fleet_release(owner_q, &result);
        free(query);
        if (e != ESP_OK)
          return json_reply(req, "409 Conflict", result);
        return json_reply(req, "200 OK", result);
      }
      free(query);
    }
    return error(req, "400 Bad Request", "invalid_request", "Expected {\"owner\":\"token\"}");
  }
  const cJSON *owner = cJSON_GetObjectItemCaseSensitive(body, "owner");
  if (!owner || !cJSON_IsString(owner) || !owner->valuestring[0]) {
    cJSON_Delete(body);
    return error(req, "400 Bad Request", "invalid_request", "Expected {\"owner\":\"token\"}");
  }
  cJSON *result = NULL;
  esp_err_t e = magiclink_fleet_release(owner->valuestring, &result);
  cJSON_Delete(body);
  if (e != ESP_OK)
    return json_reply(req, "409 Conflict", result);
  return json_reply(req, "200 OK", result);
}

static esp_err_t network_get(httpd_req_t *req) {
  cJSON *o = NULL;
  esp_err_t e = network.get ? network.get(&o) : ESP_ERR_NOT_SUPPORTED;
  if (e != ESP_OK || !o) {
    cJSON_Delete(o);
    return error(req, "503 Service Unavailable", "network_unavailable", "Network status unavailable");
  }
  return json_reply(req, "200 OK", o);
}
static esp_err_t network_scan(httpd_req_t *req) {
  cJSON *o = NULL;
  esp_err_t e = network.scan ? network.scan(&o) : ESP_ERR_NOT_SUPPORTED;
  if (e != ESP_OK || !o) {
    cJSON_Delete(o);
    return error(req, "503 Service Unavailable", "network_unavailable", "Network scan unavailable");
  }
  return json_reply(req, "200 OK", o);
}
static esp_err_t network_set(httpd_req_t *req) {
  if (!control(req))
    return error(req, "409 Conflict", "control_required", "A live control connection is required");
  if (flash_active())
    return error(req, "409 Conflict", "flash_busy", "Flash job in progress");
  cJSON *body = read_json(req);
  if (!body)
    return error(req, "400 Bad Request", "invalid_request", "Invalid JSON");
  esp_err_t e = network.set ? network.set(body) : ESP_ERR_NOT_SUPPORTED;
  cJSON_Delete(body);
  if (e == ESP_ERR_INVALID_ARG)
    return error(req, "422 Unprocessable Entity", "invalid_network", "Invalid network configuration");
  if (e != ESP_OK)
    return error(req, "503 Service Unavailable", "network_unavailable", "Network configuration unavailable");
  cJSON *out = cJSON_CreateObject();
  cJSON_AddBoolToObject(out, "accepted", true);
  return json_reply(req, "202 Accepted", out);
}
#define put16 ml_put16
#define put32 ml_put32
#define put64 ml_put64
typedef struct {
  int fd;
  uint64_t id;
  char text[256];
} event_job_t;
static unsigned event_pending;
typedef struct {
  int fd;
  uint64_t id;
  bool close;
} heartbeat_job_t;
static void heartbeat_work(void *arg) {
  heartbeat_job_t *job = arg;
  bool live = false;
  uint64_t now = esp_timer_get_time();
  portENTER_CRITICAL(&session_lock);
  for (int i = 0; i < 4; i++)
    if (sessions[i] && sessions[i]->id == job->id && sessions[i]->fd == job->fd) {
      session_t *s = sessions[i];
      s->heartbeat_pending = false;
      live = !job->close ||
             (s->hello ? now - s->last_activity_us >= UINT64_C(30000000) : now - s->created_us >= UINT64_C(5000000));
      break;
    }
  portEXIT_CRITICAL(&session_lock);
  if (live) {
    if (job->close)
      httpd_sess_trigger_close(server, job->fd);
    else {
      httpd_ws_frame_t frame = {.type = HTTPD_WS_TYPE_PING, .len = 0};
      if (httpd_ws_send_frame_async(server, job->fd, &frame) != ESP_OK)
        httpd_sess_trigger_close(server, job->fd);
    }
  }
  free(job);
}
static void heartbeat_task(void *arg) {
  (void)arg;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(5000));
    uint64_t now = esp_timer_get_time();
    for (int i = 0; i < 4; i++) {
      portENTER_CRITICAL(&session_lock);
      session_t *s = sessions[i];
      bool close =
          s && (s->hello ? now - s->last_activity_us >= UINT64_C(30000000) : now - s->created_us >= UINT64_C(5000000));
      bool ping = s && s->hello && now - s->last_ping_us >= UINT64_C(10000000);
      bool queue = s && !s->heartbeat_pending && (close || ping);
      int fd = queue ? s->fd : -1;
      uint64_t id = queue ? s->id : 0;
      if (queue) {
        s->heartbeat_pending = true;
        if (!close)
          s->last_ping_us = now;
      }
      portEXIT_CRITICAL(&session_lock);
      if (!queue)
        continue;
      heartbeat_job_t *job = malloc(sizeof(*job));
      if (job)
        *job = (heartbeat_job_t){fd, id, close};
      if (!job || httpd_queue_work(server, heartbeat_work, job) != ESP_OK) {
        free(job);
        portENTER_CRITICAL(&session_lock);
        for (int j = 0; j < 4; j++)
          if (sessions[j] && sessions[j]->id == id && sessions[j]->fd == fd) {
            sessions[j]->heartbeat_pending = false;
            break;
          }
        portEXIT_CRITICAL(&session_lock);
      }
    }
  }
}
static void send_event(void *arg) {
  event_job_t *job = arg;
  bool live = false;
  portENTER_CRITICAL(&session_lock);
  for (int i = 0; i < 4; i++)
    if (sessions[i] && sessions[i]->id == job->id && sessions[i]->fd == job->fd) {
      live = true;
      break;
    }
  if (event_pending)
    event_pending--;
  portEXIT_CRITICAL(&session_lock);
  if (live) {
    httpd_ws_frame_t f = {.type = HTTPD_WS_TYPE_TEXT, .payload = (uint8_t *)job->text, .len = strlen(job->text)};
    httpd_ws_send_frame_async(server, job->fd, &f);
  }
  free(job);
}
static void broadcast_event(const char *event, uint32_t stream, const char *reason) {
  broadcast_event_source(event, stream, reason, NULL);
}
static void broadcast_event_source(const char *event, uint32_t stream, const char *reason, const char *source) {
  for (int i = 0; i < 4; i++) {
    portENTER_CRITICAL(&session_lock);
    session_t *s = sessions[i];
    bool can_send = s && s->hello && event_pending < 8;
    uint64_t id = can_send ? s->id : 0;
    int fd = can_send ? s->fd : -1;
    if (can_send)
      event_pending++;
    portEXIT_CRITICAL(&session_lock);
    if (!can_send)
      continue;
    event_job_t *job = malloc(sizeof(*job));
    if (job) {
      job->id = id;
      job->fd = fd;
      snprintf(job->text, sizeof(job->text),
               "{\"event\":\"%s\",\"data\":{\"stream_id\":%" PRIu32 ",\"reason\":\"%s\",\"source\":\"%s\"}}", event,
               stream, reason, source ? source : "");
    }
    if (!job || httpd_queue_work(server, send_event, job) != ESP_OK) {
      free(job);
      portENTER_CRITICAL(&session_lock);
      event_pending--;
      portEXIT_CRITICAL(&session_lock);
    }
  }
}
static void send_uart(void *arg) {
  send_job_t *job = arg;
  session_t *s = NULL;
  uint64_t dropped = job->dropped;
  portENTER_CRITICAL(&session_lock);
  for (int i = 0; i < 4; i++)
    if (sessions[i] && sessions[i]->id == job->id && sessions[i]->fd == job->fd) {
      s = sessions[i];
      break;
    }
  if (s) {
    s->pending[job->source_slot] = false;
    uint32_t stream =
        (uint32_t)(job->data[8] | job->data[9] << 8 | job->data[10] << 16 | (uint32_t)job->data[11] << 24);
    bool subscribed = job->source_slot == 0 ? s->uart_sub && stream == uart_stream
                      : job->source_slot == 1
                          ? s->memory_sub && sampler.active && stream == sampler.stream
                          : s->rtt_sub[job->source_slot - 2] && rtt_service.enabled && rtt_service.bound &&
                                stream == rtt_service.stream[job->source_slot - 2];
    if (!subscribed)
      s = NULL;
  }
  portEXIT_CRITICAL(&session_lock);
  if (s) {
    uint32_t stream_id =
        (uint32_t)(job->data[8] | job->data[9] << 8 | job->data[10] << 16 | (uint32_t)job->data[11] << 24);
    if (s->announced[job->source_slot] != stream_id) {
      char metadata[192];
      snprintf(metadata, sizeof(metadata),
               "{\"event\":\"stream.started\",\"data\":{\"stream_id\":%" PRIu32
               ",\"source\":\"%s\",\"reason\":\"subscribed\"}}",
               stream_id, job->source);
      httpd_ws_frame_t notice = {.type = HTTPD_WS_TYPE_TEXT, .payload = (uint8_t *)metadata, .len = strlen(metadata)};
      if (httpd_ws_send_frame_async(server, job->fd, &notice) != ESP_OK) {
        httpd_sess_trigger_close(server, job->fd);
        free(job);
        return;
      }
      s->announced[job->source_slot] = stream_id;
    }
    if (job->upstream_gap) {
      char event[160];
      snprintf(event, sizeof(event),
               "{\"event\":\"stream.gap\",\"data\":{\"stream_id\":%" PRIu32
               ",\"reason\":\"uart_overflow\",\"lost_bytes\":null}}",
               (uint32_t)(job->data[8] | job->data[9] << 8 | job->data[10] << 16 | (uint32_t)job->data[11] << 24));
      httpd_ws_frame_t gap = {.type = HTTPD_WS_TYPE_TEXT, .payload = (uint8_t *)event, .len = strlen(event)};
      httpd_ws_send_frame_async(server, job->fd, &gap);
      job->data[4] |= 1;
    }
    if (dropped) {
      char event[160];
      snprintf(event, sizeof(event),
               "{\"event\":\"stream.gap\",\"data\":{\"stream_id\":%" PRIu32
               ",\"reason\":\"slow_client\",\"lost_bytes\":\"%" PRIu64 "\"}}",
               (uint32_t)(job->data[8] | job->data[9] << 8 | job->data[10] << 16 | (uint32_t)job->data[11] << 24),
               dropped);
      httpd_ws_frame_t gap = {.type = HTTPD_WS_TYPE_TEXT, .payload = (uint8_t *)event, .len = strlen(event)};
      httpd_ws_send_frame_async(server, job->fd, &gap);
      job->data[4] |= 1;
    }
    httpd_ws_frame_t f = {.type = HTTPD_WS_TYPE_BINARY, .payload = job->data, .len = job->len};
    if (httpd_ws_send_frame_async(server, job->fd, &f) != ESP_OK)
      httpd_sess_trigger_close(server, job->fd);
  }
  free(job);
}
static void publish_stream(const uint8_t *data, size_t len, uint8_t kind, uint32_t stream_id, uint32_t seq,
                           uint64_t timestamp, uint64_t position, unsigned slot) {
  if (!len || len > 1964)
    return;
  if (slot >= 4)
    return;
  char source[32] = "uart/0/rx";
  portENTER_CRITICAL(&session_lock);
  bool live = slot == 0   ? uart_enabled && stream_id == uart_stream
              : slot == 1 ? sampler.active && stream_id == sampler.stream
                          : rtt_service.enabled && rtt_service.bound && stream_id == rtt_service.stream[slot - 2];
  if (slot == 1)
    snprintf(source, sizeof(source), "memory/%" PRIu32, sampler.id);
  else if (slot >= 2)
    snprintf(source, sizeof(source), "rtt/up/%u", slot - 2);
  portEXIT_CRITICAL(&session_lock);
  if (!live)
    return;
  for (int i = 0; i < 4; i++) {
    portENTER_CRITICAL(&session_lock);
    session_t *s = sessions[i];
    if (!s || (slot == 0 ? !s->uart_sub : slot == 1 ? !s->memory_sub : !s->rtt_sub[slot - 2])) {
      portEXIT_CRITICAL(&session_lock);
      continue;
    }
    if (s->pending[slot]) {
      s->dropped[slot] += len;
      portEXIT_CRITICAL(&session_lock);
      continue;
    }
    s->pending[slot] = true;
    uint64_t id = s->id;
    int fd = s->fd;
    uint64_t dropped = s->dropped[slot];
    bool upstream_gap = slot == 0 && s->upstream_gap;
    s->dropped[slot] = 0;
    if (slot == 0)
      s->upstream_gap = false;
    portEXIT_CRITICAL(&session_lock);
    send_job_t *job = calloc(1, sizeof(*job) + 40 + len);
    if (job) {
      job->id = id;
      job->fd = fd;
      job->len = 40 + len;
      job->dropped = dropped;
      job->upstream_gap = upstream_gap;
      job->source_slot = slot;
      memcpy(job->source, source, sizeof(job->source));
      ml_envelope(job->data, kind, stream_id, seq, timestamp, position, len);
      memcpy(job->data + 40, data, len);
    }
    if (!job || httpd_queue_work(server, send_uart, job) != ESP_OK) {
      free(job);
      portENTER_CRITICAL(&session_lock);
      for (int j = 0; j < 4; j++)
        if (sessions[j] && sessions[j]->id == id) {
          sessions[j]->pending[slot] = false;
          sessions[j]->dropped[slot] += len + dropped;
          sessions[j]->upstream_gap |= upstream_gap;
          break;
        }
      portEXIT_CRITICAL(&session_lock);
    }
  }
}
static void uart_task(void *arg) {
  (void)arg;
  uint8_t data[512];
  for (;;) {
    uart_event_t event;
    if (xQueueReceive(uart_events, &event, portMAX_DELAY) != pdTRUE)
      continue;
    if (event.type == UART_FIFO_OVF || event.type == UART_BUFFER_FULL) {
      uart_flush_input(UART_NUM_1);
      xQueueReset(uart_events);
      portENTER_CRITICAL(&session_lock);
      for (int i = 0; i < 4; i++)
        if (sessions[i] && sessions[i]->uart_sub)
          sessions[i]->upstream_gap = true;
      portEXIT_CRITICAL(&session_lock);
    } else if (event.type == UART_DATA) {
      size_t remaining = event.size;
      while (remaining) {
        int n = uart_read_bytes(UART_NUM_1, data, remaining < sizeof(data) ? remaining : sizeof(data), 0);
        if (n <= 0)
          break;
        if (uart_enabled) {
          portENTER_CRITICAL(&session_lock);
          uint64_t position = uart_position;
          uart_position += n;
          uint32_t stream = uart_stream, sequence = uart_sequence++;
          portEXIT_CRITICAL(&session_lock);
          publish_stream(data, n, 1, stream, sequence, esp_timer_get_time(), position, 0);
        }
        remaining -= n;
      }
    }
  }
}
static esp_err_t uart_config(httpd_req_t *req) {
  if (!control(req))
    return error(req, "409 Conflict", "control_required", "A live control connection is required");
  if (flash_active())
    return error(req, "409 Conflict", "flash_busy", "Flash job in progress");
  cJSON *o = read_json(req);
  if (!o)
    return error(req, "400 Bad Request", "invalid_request", "Invalid JSON");
  cJSON *enabled = cJSON_GetObjectItemCaseSensitive(o, "enabled"),
        *baud = cJSON_GetObjectItemCaseSensitive(o, "baud_rate"), *pin = cJSON_GetObjectItemCaseSensitive(o, "rx_gpio"),
        *bits = cJSON_GetObjectItemCaseSensitive(o, "data_bits"),
        *parity = cJSON_GetObjectItemCaseSensitive(o, "parity"),
        *stop = cJSON_GetObjectItemCaseSensitive(o, "stop_bits"), *usage = cJSON_GetObjectItemCaseSensitive(o, "usage");
  if (!cJSON_IsBool(enabled)) {
    cJSON_Delete(o);
    return error(req, "422 Unprocessable Entity", "invalid_uart_config", "enabled is required");
  }
  if (!cJSON_IsTrue(enabled)) {
    if (uart_enabled)
      broadcast_event("stream.ended", uart_stream, "disabled");
    uart_enabled = false;
    portENTER_CRITICAL(&session_lock);
    for (int i = 0; i < 4; i++)
      if (sessions[i])
        sessions[i]->uart_sub = false;
    portEXIT_CRITICAL(&session_lock);
    cJSON_Delete(o);
    cJSON *out = cJSON_CreateObject();
    cJSON_AddBoolToObject(out, "enabled", false);
    return json_reply(req, "200 OK", out);
  }
  bool valid = cJSON_IsNumber(baud) && baud->valuedouble == baud->valueint && baud->valueint >= 300 &&
               baud->valueint <= 3000000 && cJSON_IsNumber(pin) && pin->valuedouble == pin->valueint &&
               GPIO_IS_VALID_GPIO(pin->valueint) && cJSON_IsNumber(bits) && bits->valueint >= 5 &&
               bits->valueint <= 8 && cJSON_IsString(parity) &&
               (!strcmp(parity->valuestring, "none") || !strcmp(parity->valuestring, "even") ||
                !strcmp(parity->valuestring, "odd")) &&
               cJSON_IsNumber(stop) && (stop->valuedouble == 1 || stop->valuedouble == 2) && cJSON_IsString(usage) &&
               (!strcmp(usage->valuestring, "log") || !strcmp(usage->valuestring, "data"));
  if (!valid) {
    cJSON_Delete(o);
    return error(req, "422 Unprocessable Entity", "invalid_uart_config", "Invalid UART parameters or RX GPIO");
  }
  if (uart_enabled)
    broadcast_event("stream.ended", uart_stream, "reconfigured");
  uart_enabled = false;
  portENTER_CRITICAL(&session_lock);
  for (int i = 0; i < 4; i++)
    if (sessions[i])
      sessions[i]->uart_sub = false;
  portEXIT_CRITICAL(&session_lock);
  uart_config_t cfg = {.baud_rate = baud->valueint,
                       .data_bits = UART_DATA_5_BITS + bits->valueint - 5,
                       .parity = !strcmp(parity->valuestring, "even")  ? UART_PARITY_EVEN
                                 : !strcmp(parity->valuestring, "odd") ? UART_PARITY_ODD
                                                                       : UART_PARITY_DISABLE,
                       .stop_bits = stop->valueint == 2 ? UART_STOP_BITS_2 : UART_STOP_BITS_1,
                       .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
                       .source_clk = UART_SCLK_DEFAULT};
  esp_err_t e = ESP_OK;
  if (!uart_installed) {
    e = uart_driver_install(UART_NUM_1, 2048, 0, 16, &uart_events, 0);
    if (e == ESP_OK) {
      uart_installed = true;
      if (xTaskCreatePinnedToCore(uart_task, "ml_uart", 3072, NULL, 5, NULL, MAGICLINK_WEB_CORE) != pdPASS) {
        uart_driver_delete(UART_NUM_1);
        uart_installed = false;
        e = ESP_ERR_NO_MEM;
      }
    }
  }
  if (e == ESP_OK)
    e = uart_param_config(UART_NUM_1, &cfg);
  if (e == ESP_OK)
    e = uart_set_pin(UART_NUM_1, UART_PIN_NO_CHANGE, pin->valueint, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
  if (e == ESP_OK) {
    uart_enabled = false;
    uart_flush_input(UART_NUM_1);
    portENTER_CRITICAL(&session_lock);
    uart_stream = ++stream_counter;
    uart_sequence = 0;
    uart_position = 0;
    for (int i = 0; i < 4; i++)
      if (sessions[i])
        sessions[i]->uart_sub = false;
    portEXIT_CRITICAL(&session_lock);
    strcpy(uart_usage, usage->valuestring);
    uart_enabled = true;
    broadcast_event("stream.started", uart_stream, "configured");
  }
  cJSON_Delete(o);
  if (e != ESP_OK)
    return error(req, "503 Service Unavailable", "uart_unavailable", "UART configuration failed");
  cJSON *out = cJSON_CreateObject();
  cJSON_AddBoolToObject(out, "enabled", true);
  return json_reply(req, "200 OK", out);
}

static bool parse_address(const cJSON *j, uint32_t *value) {
  if (!cJSON_IsString(j) || strncmp(j->valuestring, "0x", 2) || !j->valuestring[2])
    return false;
  const char *p = j->valuestring + 2;
  uint64_t n = 0;
  for (; *p; p++) {
    unsigned d;
    if (*p >= '0' && *p <= '9')
      d = *p - '0';
    else if (*p >= 'a' && *p <= 'f')
      d = *p - 'a' + 10;
    else if (*p >= 'A' && *p <= 'F')
      d = *p - 'A' + 10;
    else
      return false;
    n = (n << 4) | d;
    if (n > UINT32_MAX)
      return false;
  }
  *value = n;
  return true;
}
static void rtt_unbind(const char *state, const char *reason) { rtt_unbind_revision(state, reason, UINT32_MAX); }
static void rtt_unbind_revision(const char *state, const char *reason, uint32_t revision) {
  uint32_t streams[2];
  bool bound;
  portENTER_CRITICAL(&session_lock);
  if (revision != UINT32_MAX && rtt_service.revision != revision) {
    portEXIT_CRITICAL(&session_lock);
    return;
  }
  bound = rtt_service.bound;
  memcpy(streams, rtt_service.stream, sizeof(streams));
  rtt_service.bound = false;
  rtt_service.mask = 0;
  rtt_service.state = state;
  if (!strcmp(state, "paused") || !strcmp(state, "waiting_running") || !strcmp(state, "waiting_target"))
    rtt_service.wait_running = true;
  portEXIT_CRITICAL(&session_lock);
  if (bound)
    for (unsigned i = 0; i < 2; ++i) {
      char source[16];
      snprintf(source, sizeof(source), "rtt/up/%u", i);
      broadcast_event_source("stream.ended", streams[i], reason, source);
    }
}
static void rtt_receive(uint32_t channel, const uint8_t *data, size_t length, void *context) {
  (void)context;
  if (channel >= 2)
    return;
  size_t available = sizeof(rtt_received[channel]) - rtt_received_length[channel];
  size_t copied = length < available ? length : available;
  memcpy(rtt_received[channel] + rtt_received_length[channel], data, copied);
  rtt_received_length[channel] += copied;
  rtt_received_overflow[channel] |= copied != length;
}
static esp_err_t rtt_config(httpd_req_t *req) {
  if (!control(req))
    return error(req, "409 Conflict", "control_required", "A live control connection is required");
  if (flash_active())
    return error(req, "409 Conflict", "flash_busy", "Flash job in progress");
  cJSON *body = read_json(req);
  const cJSON *enabled = cJSON_GetObjectItemCaseSensitive(body, "enabled");
  if (!cJSON_IsBool(enabled)) {
    cJSON_Delete(body);
    return error(req, "422 Unprocessable Entity", "invalid_rtt", "enabled is required");
  }
  bool enable = cJSON_IsTrue(enabled);
  rtt_service_t requested;
  portENTER_CRITICAL(&session_lock);
  requested = rtt_service;
  portEXIT_CRITICAL(&session_lock);
  requested.fixed_cb = requested.search_start = requested.search_end = 0;
  requested.enabled = enable;
  if (enable) {
    const cJSON *fixed = cJSON_GetObjectItemCaseSensitive(body, "control_block_address");
    const cJSON *search = cJSON_GetObjectItemCaseSensitive(body, "search");
    const cJSON *period = cJSON_GetObjectItemCaseSensitive(body, "poll_period_us");
    const cJSON *channels = cJSON_GetObjectItemCaseSensitive(body, "channels");
    bool valid = (!fixed || cJSON_IsNull(fixed) || parse_address(fixed, &requested.fixed_cb)) &&
                 (!requested.fixed_cb || !(requested.fixed_cb & 3u)) && cJSON_IsNumber(period) &&
                 period->valuedouble >= 1000 && period->valuedouble <= 1000000 &&
                 period->valuedouble == period->valueint && cJSON_IsArray(channels) &&
                 cJSON_GetArraySize(channels) >= 1 && cJSON_GetArraySize(channels) <= 2;
    if (search && !cJSON_IsNull(search)) {
      const cJSON *length = cJSON_GetObjectItemCaseSensitive(search, "length");
      valid = valid && parse_address(cJSON_GetObjectItemCaseSensitive(search, "address"), &requested.search_start) &&
              cJSON_IsNumber(length) && length->valuedouble >= 24 && length->valuedouble <= 1048576 &&
              length->valuedouble == length->valueint && !((uint32_t)length->valueint & 3u) &&
              !(requested.search_start & 3u) && (uint64_t)requested.search_start + length->valueint <= UINT32_MAX;
      if (valid)
        requested.search_end = requested.search_start + length->valueint;
    }
    unsigned seen = 0;
    const cJSON *channel;
    cJSON_ArrayForEach(channel, channels) {
      const cJSON *id = cJSON_GetObjectItemCaseSensitive(channel, "id"),
                  *usage = cJSON_GetObjectItemCaseSensitive(channel, "usage");
      if (!cJSON_IsNumber(id) || (id->valuedouble != 0 && id->valuedouble != 1) || !cJSON_IsString(usage) ||
          (strcmp(usage->valuestring, "log") && strcmp(usage->valuestring, "data"))) {
        valid = false;
        break;
      }
      unsigned bit = 1u << id->valueint;
      if (seen & bit) {
        valid = false;
        break;
      }
      seen |= bit;
      strcpy(requested.usage[id->valueint], usage->valuestring);
    }
    requested.selected_mask = seen;
    magiclink_debug_status_t target = magiclink_debug_status();
    if (!valid) {
      cJSON_Delete(body);
      return error(req, "422 Unprocessable Entity", "invalid_rtt", "Invalid RTT address, range, period or channels");
    }
    if (!target.backend_available || !target.target_connected) {
      cJSON_Delete(body);
      return error(req, "503 Service Unavailable", "backend_unavailable", "Connect a target before enabling RTT");
    }
    if ((requested.fixed_cb && !magiclink_debug_ram_contains(requested.fixed_cb, 24)) ||
        (requested.search_end &&
         !magiclink_debug_ram_contains(requested.search_start, requested.search_end - requested.search_start))) {
      cJSON_Delete(body);
      return error(req, "422 Unprocessable Entity", "invalid_range", "RTT must use accessible target RAM");
    }
    requested.period = period->valueint;
    requested.epoch = target.target_epoch;
  }
  cJSON_Delete(body);
  rtt_unbind(enable ? "searching" : "disabled", "configured");
  portENTER_CRITICAL(&session_lock);
  requested.revision = rtt_service.revision + 1;
  requested.bound = false;
  requested.mask = 0;
  requested.fixed_invalidated = false;
  requested.stream[0] = ++stream_counter;
  requested.stream[1] = ++stream_counter;
  requested.state = enable ? "searching" : "disabled";
  rtt_service = requested;
  portEXIT_CRITICAL(&session_lock);
  xTaskNotifyGive(rtt_task_handle);
  cJSON *out = cJSON_CreateObject();
  cJSON_AddBoolToObject(out, "enabled", enable);
  cJSON_AddStringToObject(out, "state", requested.state);
  cJSON_AddNumberToObject(out, "poll_period_us", requested.period);
  return json_reply(req, "200 OK", out);
}
static void rtt_task(void *arg) {
  (void)arg;
  uint32_t revision = UINT32_MAX;
  bool started = false, await_running = false;
  uint64_t deadline = 0, retry_at = 0, last_subscriber = 0;
  for (;;) {
    if (magiclink_debug_maintenance_active()) {
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }
    rtt_service_t current;
    bool subscribed = false;
    portENTER_CRITICAL(&session_lock);
    current = rtt_service;
    for (unsigned i = 0; i < 4; ++i)
      if (sessions[i] && (sessions[i]->rtt_sub[0] || sessions[i]->rtt_sub[1]))
        subscribed = true;
    portEXIT_CRITICAL(&session_lock);
    uint64_t now = esp_timer_get_time();
    if (revision != current.revision) {
      magiclink_rtt_stop();
      started = false;
      revision = current.revision;
      deadline = retry_at = 0;
      last_subscriber = now;
      await_running = current.wait_running;
    }
    if (!current.enabled) {
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      continue;
    }
    if (current.wait_running && !await_running) {
      magiclink_rtt_stop();
      started = false;
      deadline = 0;
      await_running = true;
    }
    magiclink_debug_status_t target = magiclink_debug_status();
    bool flashing = flash_active();
    if (!target.target_connected || flashing) {
      if (started)
        magiclink_rtt_stop();
      started = false;
      deadline = 0;
      rtt_unbind_revision(flashing ? "paused" : "waiting_target", flashing ? "flash" : "disconnected", revision);
      if (flashing) {
        portENTER_CRITICAL(&session_lock);
        if (rtt_service.revision == revision) {
          rtt_service.fixed_invalidated |= rtt_service.fixed_cb != 0;
          rtt_service.fixed_cb = 0;
        }
        portEXIT_CRITICAL(&session_lock);
      }
      await_running = true;
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20) ?: 1);
      continue;
    }
    if (target.target_epoch != current.epoch) {
      magiclink_rtt_stop();
      started = false;
      deadline = 0;
      await_running = true;
      rtt_unbind_revision("waiting_running", "target_changed", revision);
      portENTER_CRITICAL(&session_lock);
      if (rtt_service.revision == revision) {
        rtt_service.epoch = target.target_epoch;
        rtt_service.fixed_invalidated |= rtt_service.fixed_cb != 0;
        rtt_service.fixed_cb = 0;
      }
      portEXIT_CRITICAL(&session_lock);
      continue;
    }
    if (await_running) {
      bool running = false;
      if (magiclink_debug_running(&running) != ESP_OK || !running) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20) ?: 1);
        continue;
      }
      await_running = false;
      portENTER_CRITICAL(&session_lock);
      if (rtt_service.revision == revision)
        rtt_service.wait_running = false;
      portEXIT_CRITICAL(&session_lock);
      deadline = retry_at = 0;
      last_subscriber = now;
    }
    if (subscribed)
      last_subscriber = now;
    if (!subscribed && current.bound && now - last_subscriber >= UINT64_C(5000000)) {
      magiclink_rtt_stop();
      started = false;
      deadline = 0;
      rtt_unbind_revision("idle", "no_subscribers", revision);
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20) ?: 1);
      continue;
    }
    if ((!strcmp(current.state, "idle") && !subscribed) || !strcmp(current.state, "error")) {
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20) ?: 1);
      continue;
    }
    if (!started && now < retry_at) {
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20) ?: 1);
      continue;
    }
    if (!started) {
      if (!deadline)
        deadline = now + UINT64_C(10000000);
      esp_err_t result = magiclink_rtt_start(current.fixed_cb, current.search_start, current.search_end, current.epoch,
                                             rtt_receive, NULL);
      if (result != ESP_OK) {
        if (now >= deadline)
          rtt_unbind_revision("error", "recovery_timeout", revision);
        retry_at = now + UINT64_C(500000);
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20) ?: 1);
        continue;
      }
      started = true;
      magiclink_rtt_set_channels(current.selected_mask);
    }
    memset(rtt_received_length, 0, sizeof(rtt_received_length));
    memset(rtt_received_overflow, 0, sizeof(rtt_received_overflow));
    esp_err_t polled = magiclink_rtt_poll();
    bool found = polled == ESP_OK && magiclink_rtt_found();
    magiclink_debug_status_t after = magiclink_debug_status();
    portENTER_CRITICAL(&session_lock);
    bool current_config = rtt_service.revision == revision && rtt_service.enabled;
    portEXIT_CRITICAL(&session_lock);
    if (!current_config || after.target_epoch != current.epoch || !after.target_connected)
      continue;
    if (!found) {
      if (current.bound || polled != ESP_OK) {
        rtt_unbind_revision("recovering", "read_failed", revision);
        magiclink_rtt_stop();
        started = false;
        retry_at = now + UINT64_C(500000);
        if (!deadline)
          deadline = now + UINT64_C(10000000);
      }
      if (deadline && now >= deadline) {
        magiclink_rtt_stop();
        started = false;
        rtt_unbind_revision("error", "recovery_timeout", revision);
      }
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20) ?: 1);
      continue;
    }
    uint32_t mask = magiclink_rtt_channel_mask();
    portENTER_CRITICAL(&session_lock);
    if (rtt_service.revision == revision)
      rtt_service.mask = mask;
    portEXIT_CRITICAL(&session_lock);
    if (!current.bound) {
      portENTER_CRITICAL(&session_lock);
      if (rtt_service.revision != revision || !rtt_service.enabled) {
        portEXIT_CRITICAL(&session_lock);
        continue;
      }
      rtt_service.bound = true;
      rtt_service.mask = mask;
      rtt_service.state = "running";
      for (unsigned i = 0; i < 2; ++i) {
        rtt_service.stream[i] = ++stream_counter;
        rtt_service.sequence[i] = 0;
        rtt_service.position[i] = 0;
      }
      current = rtt_service;
      portEXIT_CRITICAL(&session_lock);
      for (unsigned i = 0; i < 2; ++i) {
        char source[16];
        snprintf(source, sizeof(source), "rtt/up/%u", i);
        broadcast_event_source("stream.started", current.stream[i], "bound", source);
      }
      last_subscriber = now;
    }
    deadline = 0;
    for (unsigned i = 0; i < 2; ++i)
      if (rtt_received_length[i]) {
        portENTER_CRITICAL(&session_lock);
        if (rtt_service.revision != revision || !rtt_service.bound) {
          portEXIT_CRITICAL(&session_lock);
          break;
        }
        uint32_t stream = rtt_service.stream[i], sequence = rtt_service.sequence[i]++;
        uint64_t position = rtt_service.position[i];
        rtt_service.position[i] += rtt_received_length[i];
        portEXIT_CRITICAL(&session_lock);
        if (rtt_received_overflow[i])
          broadcast_event("stream.gap", stream, "rtt_delivery_overflow");
        publish_stream(rtt_received[i], rtt_received_length[i], 1, stream, sequence, esp_timer_get_time(), position,
                       i + 2);
      }
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS((current.period + 999) / 1000) ?: 1);
  }
}
static esp_err_t sampler_create(httpd_req_t *req) {
  if (!control(req))
    return error(req, "409 Conflict", "control_required", "A live control connection is required");
  if (flash_active())
    return error(req, "409 Conflict", "flash_busy", "Flash job in progress");
  cJSON *body = read_json(req);
  if (!body)
    return error(req, "400 Bad Request", "invalid_request", "Invalid JSON");
  cJSON *epoch = cJSON_GetObjectItemCaseSensitive(body, "target_epoch"),
        *period = cJSON_GetObjectItemCaseSensitive(body, "period_us"),
        *ranges = cJSON_GetObjectItemCaseSensitive(body, "ranges");
  if (!cJSON_IsNumber(epoch) || epoch->valuedouble < 0 || epoch->valuedouble > UINT32_MAX ||
      epoch->valuedouble != (uint32_t)epoch->valuedouble || !cJSON_IsNumber(period) || period->valuedouble < 1000 ||
      period->valuedouble > UINT32_MAX || period->valuedouble != (uint32_t)period->valuedouble ||
      !cJSON_IsArray(ranges) || cJSON_GetArraySize(ranges) < 1 || cJSON_GetArraySize(ranges) > 32) {
    cJSON_Delete(body);
    return error(req, "422 Unprocessable Entity", "invalid_sampler", "Invalid epoch, period or ranges");
  }
  uint32_t ids[32];
  sample_range_t requested[32];
  size_t total = 0;
  bool allowed = true;
  for (int i = 0; i < cJSON_GetArraySize(ranges); i++) {
    cJSON *r = cJSON_GetArrayItem(ranges, i), *id = cJSON_GetObjectItemCaseSensitive(r, "id"),
          *len = cJSON_GetObjectItemCaseSensitive(r, "length");
    uint32_t addr;
    if (!cJSON_IsNumber(id) || id->valuedouble < 0 || id->valuedouble > UINT32_MAX ||
        id->valuedouble != (uint32_t)id->valuedouble || !cJSON_IsNumber(len) || len->valuedouble < 1 ||
        len->valuedouble > 1024 || len->valuedouble != (uint32_t)len->valuedouble ||
        !parse_address(cJSON_GetObjectItemCaseSensitive(r, "address"), &addr) ||
        (uint64_t)addr + (uint32_t)len->valuedouble > (UINT64_C(1) << 32)) {
      cJSON_Delete(body);
      return error(req, "422 Unprocessable Entity", "invalid_sampler", "Invalid range");
    }
    ids[i] = (uint32_t)id->valuedouble;
    requested[i] = (sample_range_t){ids[i], addr, (uint32_t)len->valuedouble};
    for (int j = 0; j < i; j++)
      if (ids[j] == ids[i]) {
        cJSON_Delete(body);
        return error(req, "422 Unprocessable Entity", "invalid_sampler", "Duplicate range ID");
      }
    total += (uint32_t)len->valuedouble;
    if (total > 1024) {
      cJSON_Delete(body);
      return error(req, "422 Unprocessable Entity", "invalid_sampler", "Range budget exceeded");
    }
    if (!magiclink_debug_ram_contains(addr, (size_t)len->valuedouble))
      allowed = false;
  }
  magiclink_debug_status_t state = magiclink_debug_status();
  uint32_t requested_epoch = (uint32_t)epoch->valuedouble, requested_period = (uint32_t)period->valuedouble,
           requested_count = cJSON_GetArraySize(ranges);
  cJSON_Delete(body);
  if (!state.backend_available || !state.target_connected)
    return error(req, "503 Service Unavailable", "backend_unavailable", "Target backend is not configured");
  if (requested_epoch != state.target_epoch)
    return error(req, "409 Conflict", "target_epoch_changed", "Target epoch changed");
  if (!allowed)
    return error(req, "422 Unprocessable Entity", "invalid_range", "Range is not accessible RAM");
  char id_text[32];
  if (httpd_req_get_hdr_value_str(req, "X-MagicLink-Connection", id_text, sizeof(id_text)) != ESP_OK)
    return error(req, "409 Conflict", "control_required", "Control lost");
  uint64_t owner = strtoull(id_text, NULL, 16);
  portENTER_CRITICAL(&session_lock);
  if (sampler.active) {
    portEXIT_CRITICAL(&session_lock);
    return error(req, "409 Conflict", "sampler_busy", "A sampler is already active");
  }
  sampler.active = true;
  sampler.owner = owner;
  sampler.id = ++sampler_serial;
  sampler.stream = ++stream_counter;
  sampler.epoch = requested_epoch;
  sampler.period = requested_period;
  sampler.count = requested_count;
  memcpy(sampler.ranges, requested, requested_count * sizeof(requested[0]));
  uint32_t id = sampler.id, stream_id = sampler.stream;
  portEXIT_CRITICAL(&session_lock);
  xTaskNotifyGive(sampler_task_handle);
  broadcast_event("stream.started", stream_id, "sampler_created");
  broadcast_event("sampler.state", stream_id, "running");
  cJSON *out = cJSON_CreateObject();
  char source[32];
  snprintf(source, sizeof(source), "memory/%" PRIu32, id);
  cJSON_AddNumberToObject(out, "sampler_id", id);
  cJSON_AddStringToObject(out, "source", source);
  cJSON_AddNumberToObject(out, "stream_id", stream_id);
  cJSON_AddNumberToObject(out, "target_epoch", requested_epoch);
  cJSON_AddNumberToObject(out, "period_us", requested_period);
  char config_url[64];
  snprintf(config_url, sizeof(config_url), "/api/v1/samplers/%" PRIu32, id);
  cJSON_AddStringToObject(out, "config_url", config_url);
  return json_reply(req, "201 Created", out);
}
static void sampling_task(void *arg) {
  (void)arg;
  uint64_t round = 0, next = 0;
  uint32_t last_id = 0;
  for (;;) {
    if (magiclink_debug_maintenance_active()) {
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }
    sampler_t current;
    portENTER_CRITICAL(&session_lock);
    current = sampler;
    portEXIT_CRITICAL(&session_lock);
    if (!current.active) {
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      continue;
    }
    magiclink_debug_status_t status = magiclink_debug_status();
    if (!status.backend_available || !status.target_connected || status.target_epoch != current.epoch ||
        !magiclink_debug_control_is_owner(MAGICLINK_OWNER_WS, current.owner)) {
      broadcast_event("stream.ended", current.stream, "target_or_control_lost");
      broadcast_event("sampler.state", current.stream, "stopped");
      portENTER_CRITICAL(&session_lock);
      if (sampler.id == current.id) {
        sampler.active = false;
        for (int i = 0; i < 4; i++)
          if (sessions[i])
            sessions[i]->memory_sub = false;
      }
      portEXIT_CRITICAL(&session_lock);
      continue;
    }
    if (last_id != current.id) {
      last_id = current.id;
      round = 0;
      next = esp_timer_get_time();
      memory_sequence = 0;
    }
    uint64_t now = esp_timer_get_time();
    if (now < next) {
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS((next - now + 999) / 1000) ?: 1);
      continue;
    }
    if (now - next >= current.period) {
      uint64_t missed = (now - next) / current.period;
      round += missed;
      next += missed * current.period;
    }
    uint8_t payload[1924];
    size_t used = 4;
    put32(payload, current.count);
    uint64_t first = esp_timer_get_time();
    for (unsigned i = 0; i < current.count; i++) {
      sample_range_t *r = &current.ranges[i];
      uint64_t started = esp_timer_get_time();
      esp_err_t result = magiclink_debug_control_is_owner(MAGICLINK_OWNER_WS, current.owner)
                             ? magiclink_debug_read(r->address, payload + used + 28, r->length)
                             : ESP_ERR_INVALID_STATE;
      uint64_t ended = esp_timer_get_time();
      put32(payload + used, r->id);
      put16(payload + used + 4, result == ESP_OK ? 0 : result == ESP_ERR_INVALID_STATE ? 2 : 1);
      put16(payload + used + 6, 0);
      put64(payload + used + 8, started - first);
      put64(payload + used + 16, ended - started);
      put32(payload + used + 24, result == ESP_OK ? r->length : 0);
      used += 28 + (result == ESP_OK ? r->length : 0);
    }
    portENTER_CRITICAL(&session_lock);
    bool still_active = sampler.active && sampler.id == current.id;
    portEXIT_CRITICAL(&session_lock);
    if (still_active && magiclink_debug_control_is_owner(MAGICLINK_OWNER_WS, current.owner))
      publish_stream(payload, used, 2, current.stream, memory_sequence++, first, round++, 1);
    next += current.period;
  }
}
static esp_err_t sampler_item(httpd_req_t *req) {
  const char *p = req->uri + strlen("/api/v1/samplers/");
  char *end;
  unsigned long id = strtoul(p, &end, 10);
  if (!*p || *end || id > UINT32_MAX)
    return error(req, "404 Not Found", "not_found", "Sampler not found");
  if (req->method == HTTP_DELETE && !control(req))
    return error(req, "409 Conflict", "control_required", "A live control connection is required");
  sampler_t current;
  portENTER_CRITICAL(&session_lock);
  current = sampler;
  if (current.active && current.id == id && req->method == HTTP_DELETE) {
    sampler.active = false;
    for (int i = 0; i < 4; i++)
      if (sessions[i])
        sessions[i]->memory_sub = false;
  }
  portEXIT_CRITICAL(&session_lock);
  if (req->method == HTTP_DELETE && sampler_task_handle)
    xTaskNotifyGive(sampler_task_handle);
  if (current.active && current.id == id && req->method == HTTP_DELETE) {
    broadcast_event("stream.ended", current.stream, "stopped");
    broadcast_event("sampler.state", current.stream, "stopped");
  }
  if (!current.active || current.id != id)
    return error(req, "404 Not Found", "not_found", "Sampler not found");
  cJSON *out = cJSON_CreateObject();
  cJSON_AddNumberToObject(out, "sampler_id", current.id);
  cJSON_AddStringToObject(out, "state", req->method == HTTP_DELETE ? "stopped" : "running");
  cJSON_AddNumberToObject(out, "target_epoch", current.epoch);
  cJSON_AddNumberToObject(out, "period_us", current.period);
  cJSON_AddNumberToObject(out, "stream_id", current.stream);
  if (req->method == HTTP_GET) {
    cJSON *ranges = cJSON_AddArrayToObject(out, "ranges");
    for (unsigned i = 0; i < current.count; ++i) {
      cJSON *item = cJSON_CreateObject();
      char address[11];
      snprintf(address, sizeof(address), "0x%08" PRIx32, current.ranges[i].address);
      cJSON_AddNumberToObject(item, "id", current.ranges[i].id);
      cJSON_AddStringToObject(item, "address", address);
      cJSON_AddNumberToObject(item, "length", current.ranges[i].length);
      cJSON_AddItemToArray(ranges, item);
    }
  }
  return json_reply(req, "200 OK", out);
}
static esp_err_t target_action(httpd_req_t *req) {
  if (!control(req))
    return error(req, "409 Conflict", "control_required", "A live control connection is required");
  if (flash_active())
    return error(req, "409 Conflict", "flash_busy", "Flash job in progress");
  bool reset = !strcmp(req->uri, "/api/v1/target/reset"), run = false;
  if (reset) {
    cJSON *body = read_json(req), *mode = cJSON_GetObjectItemCaseSensitive(body, "run");
    if (!cJSON_IsBool(mode)) {
      cJSON_Delete(body);
      return error(req, "422 Unprocessable Entity", "invalid_request", "Reset requires run boolean");
    }
    run = cJSON_IsTrue(mode);
    cJSON_Delete(body);
  } else if (req->content_len) {
    cJSON *body = read_json(req);
    if (!body)
      return error(req, "400 Bad Request", "invalid_request", "Invalid JSON");
    cJSON_Delete(body);
  }
  if (reset || !strcmp(req->uri, "/api/v1/target/disconnect")) {
    rtt_unbind(reset ? "waiting_running" : "waiting_target", "target_changed");
    magiclink_rtt_stop();
    if (rtt_task_handle)
      xTaskNotifyGive(rtt_task_handle);
  }
  esp_err_t result;
  if (!strcmp(req->uri, "/api/v1/target/connect"))
    result = magiclink_debug_connect();
  else if (!strcmp(req->uri, "/api/v1/target/disconnect"))
    result = magiclink_debug_disconnect();
  else if (!strcmp(req->uri, "/api/v1/target/halt"))
    result = magiclink_debug_halt();
  else if (!strcmp(req->uri, "/api/v1/target/resume"))
    result = magiclink_debug_resume();
  else if (reset) {
    result = magiclink_debug_reset();
    if (result == ESP_OK)
      result = run ? magiclink_debug_resume() : magiclink_debug_halt();
  } else
    return error(req, "404 Not Found", "not_found", "Target action not found");
  if (result != ESP_OK)
    return error(req, "503 Service Unavailable", "backend_unavailable", "Target operation failed or is unsupported");
  if (reset || !strcmp(req->uri, "/api/v1/target/disconnect") || !strcmp(req->uri, "/api/v1/target/connect")) {
    portENTER_CRITICAL(&session_lock);
    bool stopped = sampler.active;
    uint32_t old_stream = sampler.stream;
    sampler.active = false;
    for (int i = 0; i < 4; i++)
      if (sessions[i])
        sessions[i]->memory_sub = false;
    portEXIT_CRITICAL(&session_lock);
    xTaskNotifyGive(sampler_task_handle);
    if (stopped) {
      broadcast_event("stream.ended", old_stream, "target_changed");
      broadcast_event("sampler.state", old_stream, "stopped");
    }
  }
  cJSON *out = cJSON_CreateObject();
  cJSON_AddStringToObject(out, "state", "succeeded");
  return json_reply(req, "200 OK", out);
}
static esp_err_t memory_read(httpd_req_t *req) {
  if (!control(req))
    return error(req, "409 Conflict", "control_required", "A live control connection is required");
  if (!lease_allows(req))
    return lease_required_error(req);
  if (flash_active())
    return error(req, "409 Conflict", "flash_busy", "Flash job in progress");
  cJSON *body = read_json(req);
  if (!body)
    return error(req, "400 Bad Request", "invalid_request", "Invalid JSON");
  cJSON *epoch = cJSON_GetObjectItemCaseSensitive(body, "target_epoch"),
        *length = cJSON_GetObjectItemCaseSensitive(body, "length");
  uint32_t addr;
  bool valid = cJSON_IsNumber(epoch) && epoch->valuedouble >= 0 && epoch->valuedouble <= UINT32_MAX &&
               epoch->valuedouble == (uint32_t)epoch->valuedouble && cJSON_IsNumber(length) &&
               length->valuedouble >= 1 && length->valuedouble <= 1024 &&
               length->valuedouble == (uint32_t)length->valuedouble &&
               parse_address(cJSON_GetObjectItemCaseSensitive(body, "address"), &addr);
  uint32_t n = valid ? (uint32_t)length->valuedouble : 0, requested_epoch = valid ? (uint32_t)epoch->valuedouble : 0;
  cJSON_Delete(body);
  if (!valid || (uint64_t)addr + n > (UINT64_C(1) << 32))
    return error(req, "422 Unprocessable Entity", "invalid_range", "Invalid memory range");
  magiclink_debug_status_t status = magiclink_debug_status();
  if (!status.backend_available || !status.target_connected)
    return error(req, "503 Service Unavailable", "backend_unavailable", "Target backend unavailable");
  if (status.target_epoch != requested_epoch)
    return error(req, "409 Conflict", "target_epoch_changed", "Target epoch changed");
  if (!magiclink_debug_ram_contains(addr, n))
    return error(req, "422 Unprocessable Entity", "invalid_range", "Range is not accessible RAM");
  uint8_t data[1024];
  if (magiclink_debug_read(addr, data, n) != ESP_OK)
    return error(req, "503 Service Unavailable", "read_failed", "Target read failed");
  httpd_resp_set_type(req, "application/octet-stream");
  return httpd_resp_send(req, (char *)data, n);
}
static esp_err_t flash_create(httpd_req_t *req) {
  if (!control(req))
    return error(req, "409 Conflict", "control_required", "A live control connection is required");
  if (!lease_allows(req))
    return lease_required_error(req);
  cJSON *body = read_json(req);
  if (!body)
    return error(req, "400 Bad Request", "invalid_request", "Invalid JSON");
  cJSON *epoch = cJSON_GetObjectItemCaseSensitive(body, "target_epoch"),
        *segments = cJSON_GetObjectItemCaseSensitive(body, "segments");
  if (!cJSON_IsNumber(epoch) || epoch->valuedouble < 0 || epoch->valuedouble > UINT32_MAX ||
      epoch->valuedouble != (uint32_t)epoch->valuedouble || !cJSON_IsArray(segments) ||
      cJSON_GetArraySize(segments) < 1 || cJSON_GetArraySize(segments) > 32) {
    cJSON_Delete(body);
    return error(req, "422 Unprocessable Entity", "invalid_manifest", "Invalid target epoch or segment count");
  }
  uint32_t starts[32], ends[32], ids[32];
  flash_segment_t parsed[32];
  int count = cJSON_GetArraySize(segments);
  for (int i = 0; i < count; i++) {
    cJSON *seg = cJSON_GetArrayItem(segments, i), *id = cJSON_GetObjectItemCaseSensitive(seg, "id"),
          *length = cJSON_GetObjectItemCaseSensitive(seg, "length"),
          *hash = cJSON_GetObjectItemCaseSensitive(seg, "sha256");
    uint32_t addr;
    bool valid = cJSON_IsNumber(id) && id->valuedouble >= 0 && id->valuedouble <= UINT32_MAX &&
                 id->valuedouble == (uint32_t)id->valuedouble && cJSON_IsNumber(length) && length->valuedouble > 0 &&
                 length->valuedouble <= UINT32_MAX && length->valuedouble == (uint32_t)length->valuedouble &&
                 cJSON_IsString(hash) && strlen(hash->valuestring) == 64 &&
                 parse_address(cJSON_GetObjectItemCaseSensitive(seg, "address"), &addr);
    if (valid)
      for (int j = 0; j < 64; j++) {
        char c = hash->valuestring[j];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
          valid = false;
          break;
        }
      }
    if (!valid || !ml_program_aligned(addr, (uint32_t)length->valuedouble) ||
        !ml_segment_valid(addr, (uint32_t)length->valuedouble, (uint32_t)id->valuedouble, starts, ends, ids, i)) {
      cJSON_Delete(body);
      return error(req, "422 Unprocessable Entity", "invalid_manifest",
                   "Invalid segment address, ID, length or SHA-256");
    }
    starts[i] = addr;
    ends[i] = addr + (uint32_t)length->valuedouble;
    ids[i] = id->valuedouble;
    parsed[i].id = ids[i];
    parsed[i].address = starts[i];
    parsed[i].length = (uint32_t)length->valuedouble;
    for (int j = 0; j < 32; j++) {
      char a = hash->valuestring[2 * j], b = hash->valuestring[2 * j + 1];
      unsigned x = a <= '9' ? a - '0' : (a | 32) - 'a' + 10, y = b <= '9' ? b - '0' : (b | 32) - 'a' + 10;
      parsed[i].hash[j] = (x << 4) | y;
    }
  }
  uint32_t requested_epoch = epoch->valuedouble;
  cJSON_Delete(body);
  magiclink_debug_status_t state = magiclink_debug_status();
  if (!state.backend_available || !state.target_connected)
    return error(req, "503 Service Unavailable", "backend_unavailable", "Target backend is not configured");
  if (state.target_epoch != requested_epoch)
    return error(req, "409 Conflict", "target_epoch_changed", "Target epoch changed");
  uint32_t base, size;
  if (magiclink_debug_flash_geometry(&base, &size) != ESP_OK)
    return error(req, "503 Service Unavailable", "flash_unavailable", "Flash geometry unavailable");
  for (int i = 0; i < count; i++)
    if (starts[i] < base || (uint64_t)ends[i] > (uint64_t)base + size)
      return error(req, "422 Unprocessable Entity", "invalid_manifest", "Segment outside target Flash");
  char owner_text[32];
  if (httpd_req_get_hdr_value_str(req, "X-MagicLink-Connection", owner_text, sizeof(owner_text)) != ESP_OK)
    return error(req, "409 Conflict", "control_required", "Control lost");
  uint64_t owner = strtoull(owner_text, NULL, 16);
  if (magiclink_debug_exclusive_acquire(MAGICLINK_OWNER_WS, owner) != ESP_OK)
    return error(req, "409 Conflict", "flash_busy", "Target is busy or control was lost");
  portENTER_CRITICAL(&session_lock);
  if (flash_job.active) {
    portEXIT_CRITICAL(&session_lock);
    magiclink_debug_exclusive_release(MAGICLINK_OWNER_WS, owner);
    return error(req, "409 Conflict", "flash_busy", "Flash job already active");
  }
  memset(&flash_job, 0, sizeof(flash_job));
  flash_job.last_data_us = esp_timer_get_time();
  flash_job.active = true;
  flash_job.owner = owner;
  flash_job.id = ++flash_serial;
  flash_job.epoch = requested_epoch;
  flash_job.flash_base = base;
  flash_job.flash_size = size;
  flash_job.count = count;
  memcpy(flash_job.segments, parsed, count * sizeof(parsed[0]));
  strcpy(flash_job.state, "queued");
  uint32_t id = flash_job.id;
  bool stopped_sampler = sampler.active;
  uint32_t stopped_stream = sampler.stream;
  sampler.active = false;
  for (int i = 0; i < 4; i++)
    if (sessions[i])
      sessions[i]->memory_sub = false;
  portEXIT_CRITICAL(&session_lock);
  if (sampler_task_handle)
    xTaskNotifyGive(sampler_task_handle);
  if (stopped_sampler) {
    broadcast_event("stream.ended", stopped_stream, "flash_started");
    broadcast_event("sampler.state", stopped_stream, "stopped");
  }
  rtt_unbind("paused", "flash");
  if (rtt_task_handle)
    xTaskNotifyGive(rtt_task_handle);
  cJSON *out = cJSON_CreateObject();
  cJSON_AddNumberToObject(out, "job_id", id);
  cJSON_AddStringToObject(out, "state", "queued");
  return json_reply(req, "202 Accepted", out);
}
static bool flash_owner_valid(uint64_t owner, uint32_t epoch) {
  magiclink_debug_status_t status = magiclink_debug_status();
  return status.backend_available && status.target_connected && status.target_epoch == epoch &&
         magiclink_debug_control_is_owner(MAGICLINK_OWNER_WS, owner);
}
static void flash_fail(const char *reason) {
  esp_err_t aborted = flash_job.started ? magiclink_debug_flash_abort() : ESP_OK;
  uint64_t owner = flash_job.owner;
  portENTER_CRITICAL(&session_lock);
  flash_job.active = aborted != ESP_OK;
  magiclink_raw_finish(&flash_job.uploads, false);
  flash_job.uploads.failed = true;
  flash_job.uploading = aborted != ESP_OK;
  strcpy(flash_job.state, "failed");
  snprintf(flash_job.error, sizeof(flash_job.error), "%s", aborted == ESP_OK ? reason : "abort_failed");
  portEXIT_CRITICAL(&session_lock);
  if (aborted == ESP_OK)
    magiclink_debug_exclusive_release(MAGICLINK_OWNER_WS, owner);
}
static void flash_worker(void *arg) {
  upload_args_t *args = arg;
  httpd_req_t *req = args->req;
  uint32_t job_id = args->job_id;
  free(args);
  flash_segment_t seg;
  uint64_t owner;
  uint32_t epoch;
  bool started;
  portENTER_CRITICAL(&session_lock);
  seg = flash_job.segments[flash_job.next];
  owner = flash_job.owner;
  epoch = flash_job.epoch;
  started = flash_job.started;
  strcpy(flash_job.state, "running");
  portEXIT_CRITICAL(&session_lock);
  uint8_t *buffer = malloc(4096);
  const char *failure = NULL;
  psa_hash_operation_t sha = PSA_HASH_OPERATION_INIT;
  size_t digest_length = 0;
  uint8_t digest[32], check[256];
  if (!buffer)
    failure = "out_of_memory";
  if (!failure && !flash_owner_valid(owner, epoch))
    failure = "control_lost";
  if (!failure && !started) {
    if (magiclink_debug_flash_begin() != ESP_OK)
      failure = "flash_begin_failed";
    else {
      portENTER_CRITICAL(&session_lock);
      flash_job.started = true;
      portEXIT_CRITICAL(&session_lock);
    }
  }
  if (!failure && (psa_crypto_init() != PSA_SUCCESS || psa_hash_setup(&sha, PSA_ALG_SHA_256) != PSA_SUCCESS))
    failure = "hash_error";
  size_t received = 0;
  uint64_t waited = 0;
  while (!failure && received < seg.length) {
    if (!flash_owner_valid(owner, epoch)) {
      failure = "control_lost";
      break;
    }
    size_t want = seg.length - received;
    if (want > 4096)
      want = 4096;
    size_t filled = 0;
    while (!failure && filled < want) {
      if (!flash_owner_valid(owner, epoch)) {
        failure = "control_lost";
        break;
      }
      uint64_t before = esp_timer_get_time();
      int got = httpd_req_recv(req, (char *)buffer + filled, want - filled);
      uint64_t elapsed = esp_timer_get_time() - before;
      if (got == HTTPD_SOCK_ERR_TIMEOUT) {
        waited += elapsed;
        if (waited >= UINT64_C(30000000))
          failure = "upload_timeout";
        continue;
      }
      if (got <= 0) {
        failure = "upload_disconnected";
        break;
      }
      waited = 0;
      if (psa_hash_update(&sha, buffer + filled, got) != PSA_SUCCESS) {
        failure = "hash_error";
        break;
      }
      filled += got;
    }
    if (failure)
      break;
    int n = filled;
    size_t offset = 0;
    while (!failure && offset < (size_t)n) {
      uint32_t address = seg.address + received + offset, base, size;
      if (!flash_owner_valid(owner, epoch)) {
        failure = "control_lost";
        break;
      }
      if (magiclink_debug_flash_sector(address, &base, &size) != ESP_OK || !size || address < base ||
          (uint64_t)address >= (uint64_t)base + size || base < flash_job.flash_base ||
          (uint64_t)base + size > (uint64_t)flash_job.flash_base + flash_job.flash_size) {
        failure = "invalid_sector";
        break;
      }
      bool erased = ml_sector_seen(flash_job.erased, flash_job.erased_count, base);
      if (!erased) {
        if (flash_job.erased_count >= 32 || magiclink_debug_flash_erase(base, size) != ESP_OK) {
          failure = "erase_failed";
          break;
        }
        flash_job.erased[flash_job.erased_count++] = base;
      }
      size_t part = n - offset, left = (uint64_t)base + size - address;
      if (part > left)
        part = left;
      if (!ml_program_aligned(address, part)) {
        failure = "invalid_sector";
        break;
      }
      if (!flash_owner_valid(owner, epoch)) {
        failure = "control_lost";
        break;
      }
      if (magiclink_debug_flash_write(address, buffer + offset, part) != ESP_OK ||
          magiclink_debug_flash_flush() != ESP_OK) {
        failure = "write_failed";
        break;
      }
      for (size_t p = 0; p < part; p += sizeof(check)) {
        size_t k = part - p < sizeof(check) ? part - p : sizeof(check);
        if (!flash_owner_valid(owner, epoch)) {
          failure = "control_lost";
          break;
        }
        if (magiclink_debug_read(address + p, check, k) != ESP_OK || memcmp(check, buffer + offset + p, k)) {
          failure = "verify_failed";
          break;
        }
      }
      offset += part;
    }
    if (!failure) {
      received += n;
      portENTER_CRITICAL(&session_lock);
      flash_job.progress += n;
      portEXIT_CRITICAL(&session_lock);
    }
  }
  if (!failure && (psa_hash_finish(&sha, digest, sizeof(digest), &digest_length) != PSA_SUCCESS ||
                   digest_length != sizeof(digest) || memcmp(digest, seg.hash, sizeof(digest))))
    failure = "digest_mismatch";
  psa_hash_abort(&sha);
  free(buffer);
  if (!failure && !flash_owner_valid(owner, epoch))
    failure = "control_lost";
  bool last = false;
  if (!failure) {
    portENTER_CRITICAL(&session_lock);
    magiclink_raw_finish(&flash_job.uploads, true);
    flash_job.next++;
    last = flash_job.next == flash_job.count;
    portEXIT_CRITICAL(&session_lock);
  }
  if (!failure && last) {
    if (magiclink_debug_flash_finish() != ESP_OK)
      failure = "flash_finish_failed";
    else if (!magiclink_debug_control_is_owner(MAGICLINK_OWNER_WS, owner))
      failure = "control_lost";
    else if (magiclink_debug_reset() != ESP_OK)
      failure = "reset_run_failed";
    else if (!magiclink_debug_control_is_owner(MAGICLINK_OWNER_WS, owner))
      failure = "control_lost";
    else if (magiclink_debug_resume() != ESP_OK)
      failure = "reset_run_failed";
  }
  if (failure) {
    flash_fail(failure);
    error(req, "503 Service Unavailable", failure, "Flash job failed");
  } else {
    portENTER_CRITICAL(&session_lock);
    flash_job.uploading = false;
    flash_job.last_data_us = esp_timer_get_time();
    if (last) {
      flash_job.active = false;
      strcpy(flash_job.state, "succeeded");
    }
    portEXIT_CRITICAL(&session_lock);
    if (last)
      magiclink_debug_exclusive_release(MAGICLINK_OWNER_WS, owner);
    cJSON *out = cJSON_CreateObject();
    cJSON_AddNumberToObject(out, "job_id", job_id);
    cJSON_AddStringToObject(out, "state", last ? "succeeded" : "running");
    json_reply(req, "200 OK", out);
  }
  httpd_req_async_handler_complete(req);
  vTaskDelete(NULL);
}
static esp_err_t flash_upload(httpd_req_t *req) {
  if (!control(req))
    return error(req, "409 Conflict", "control_required", "A live control connection is required");
  if (!lease_allows(req))
    return lease_required_error(req);
  unsigned long id, segment;
  int consumed = 0;
  if (sscanf(req->uri, "/api/v1/flash/jobs/%lu/segments/%lu%n", &id, &segment, &consumed) != 2 || req->uri[consumed])
    return error(req, "404 Not Found", "not_found", "Invalid segment path");
  char owner_text[32];
  if (httpd_req_get_hdr_value_str(req, "X-MagicLink-Connection", owner_text, sizeof(owner_text)) != ESP_OK)
    return error(req, "409 Conflict", "control_required", "Control lost");
  uint64_t owner = strtoull(owner_text, NULL, 16);
  char request_id[MAGICLINK_DEDUP_KEY_MAX + 1];
  size_t request_length = httpd_req_get_hdr_value_len(req, "X-MagicLink-Request");
  if (!request_length || request_length > MAGICLINK_DEDUP_KEY_MAX ||
      httpd_req_get_hdr_value_str(req, "X-MagicLink-Request", request_id, sizeof(request_id)) != ESP_OK)
    return error(req, "400 Bad Request", "invalid_request_id", "Binary uploads require X-MagicLink-Request");
  uint8_t request_hash[32];
  size_t hash_length;
  if (psa_crypto_init() != PSA_SUCCESS ||
      psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t *)request_id, request_length, request_hash, sizeof(request_hash),
                       &hash_length) != PSA_SUCCESS ||
      hash_length != sizeof(request_hash))
    return error(req, "503 Service Unavailable", "hash_error", "Cannot fingerprint upload request");
  portENTER_CRITICAL(&session_lock);
  bool expected = flash_job.active && !flash_job.uploading && flash_job.owner == owner && flash_job.id == id &&
                  flash_job.next < flash_job.count && flash_job.segments[flash_job.next].id == segment;
  bool length_bad = expected && req->content_len != flash_job.segments[flash_job.next].length;
  bool valid = expected && !length_bad;
  magiclink_raw_result_t reserved =
      valid ? magiclink_raw_reserve(&flash_job.uploads, flash_job.next, request_hash) : MAGICLINK_RAW_OUT_OF_ORDER;
  if (length_bad || (valid && reserved == MAGICLINK_RAW_NEW))
    flash_job.uploading = true;
  portEXIT_CRITICAL(&session_lock);
  if (length_bad) {
    flash_fail("length_mismatch");
    return error(req, "422 Unprocessable Entity", "length_mismatch", "Segment length differs from manifest");
  }
  if (!valid)
    return error(req, "409 Conflict", "invalid_segment", "Unexpected segment or length");
  if (reserved != MAGICLINK_RAW_NEW) {
    return error(req, "409 Conflict", "upload_not_replayable",
                 "No segment was written; query the flash job before sending more data");
  }
  httpd_req_t *async = NULL;
  esp_err_t e = httpd_req_async_handler_begin(req, &async);
  upload_args_t *args = e == ESP_OK ? malloc(sizeof(*args)) : NULL;
  if (!args) {
    if (async)
      httpd_req_async_handler_complete(async);
    flash_fail("upload_unavailable");
    return error(req, "503 Service Unavailable", "upload_unavailable", "Cannot start upload");
  }
  *args = (upload_args_t){async, id, segment};
  if (xTaskCreatePinnedToCore(flash_worker, "ml_flash", 6144, args, 5, NULL, MAGICLINK_WEB_CORE) != pdPASS) {
    free(args);
    httpd_req_async_handler_complete(async);
    flash_fail("upload_unavailable");
    return error(req, "503 Service Unavailable", "upload_unavailable", "Cannot start upload");
  }
  return ESP_OK;
}
static esp_err_t flash_query(httpd_req_t *req) {
  const char *p = req->uri + strlen("/api/v1/jobs/");
  char *end;
  unsigned long id = strtoul(p, &end, 10);
  if (!*p || *end)
    return error(req, "404 Not Found", "not_found", "Job not found");
  uint32_t job_id, progress;
  char state[16], job_error[32];
  portENTER_CRITICAL(&session_lock);
  job_id = flash_job.id;
  progress = flash_job.progress;
  memcpy(state, flash_job.state, sizeof(state));
  memcpy(job_error, flash_job.error, sizeof(job_error));
  portEXIT_CRITICAL(&session_lock);
  if (!job_id || job_id != id)
    return error(req, "404 Not Found", "not_found", "Job not found");
  cJSON *out = cJSON_CreateObject();
  cJSON_AddNumberToObject(out, "job_id", job_id);
  cJSON_AddStringToObject(out, "state", state);
  cJSON_AddNumberToObject(out, "bytes_written", progress);
  if (job_error[0])
    cJSON_AddStringToObject(out, "error", job_error);
  return json_reply(req, "200 OK", out);
}
static void flash_watch(void *arg) {
  (void)arg;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(200));
    portENTER_CRITICAL(&session_lock);
    bool waiting = flash_job.active && !flash_job.uploading;
    uint64_t owner = flash_job.owner, last_data = flash_job.last_data_us;
    portEXIT_CRITICAL(&session_lock);
    if (!waiting)
      continue;
    const char *reason = !magiclink_debug_control_is_owner(MAGICLINK_OWNER_WS, owner) ? "control_lost"
                         : esp_timer_get_time() - last_data >= UINT64_C(30000000)     ? "upload_timeout"
                                                                                      : NULL;
    if (!reason)
      continue;
    portENTER_CRITICAL(&session_lock);
    waiting = flash_job.active && !flash_job.uploading && flash_job.owner == owner;
    if (waiting)
      flash_job.uploading = true;
    portEXIT_CRITICAL(&session_lock);
    if (waiting)
      flash_fail(reason);
  }
}

static esp_err_t channels(httpd_req_t *req) {
  cJSON *o = cJSON_CreateObject();
  cJSON *a = cJSON_AddArrayToObject(o, "channels"), *ch = cJSON_CreateObject();
  cJSON_AddStringToObject(ch, "source", "uart/0/rx");
  cJSON_AddBoolToObject(ch, "enabled", uart_enabled);
  cJSON_AddStringToObject(ch, "usage", uart_usage);
  cJSON_AddNumberToObject(ch, "stream_id", uart_stream);
  cJSON_AddItemToArray(a, ch);
  rtt_service_t current;
  portENTER_CRITICAL(&session_lock);
  current = rtt_service;
  portEXIT_CRITICAL(&session_lock);
  for (unsigned i = 0; i < 2; ++i) {
    ch = cJSON_CreateObject();
    char source[16];
    snprintf(source, sizeof(source), "rtt/up/%u", i);
    cJSON_AddStringToObject(ch, "source", source);
    cJSON_AddBoolToObject(ch, "enabled", current.enabled);
    cJSON_AddBoolToObject(ch, "available", current.bound && (current.mask & (1u << i)));
    cJSON_AddStringToObject(ch, "usage", current.usage[i]);
    cJSON_AddStringToObject(ch, "state", current.state);
    cJSON_AddNumberToObject(ch, "stream_id", current.stream[i]);
    cJSON_AddBoolToObject(ch, "fixed_address_invalidated", current.fixed_invalidated);
    cJSON_AddItemToArray(a, ch);
  }
  return json_reply(req, "200 OK", o);
}
static esp_err_t add(const char *uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t *), bool ws) {
  httpd_uri_t route = {
      .uri = uri, .method = method, .handler = handler, .is_websocket = ws, .handle_ws_control_frames = ws};
  if (method != HTTP_GET && method != HTTP_DELETE && handler != flash_upload && handler != memory_read) {
    if (mutation_route_count >= sizeof(mutation_routes) / sizeof(mutation_routes[0]))
      return ESP_ERR_NO_MEM;
    mutation_route_t *entry = &mutation_routes[mutation_route_count++];
    entry->handler = handler;
    route.handler = mutation;
    route.user_ctx = entry;
  }
  return httpd_register_uri_handler(server, &route);
}
esp_err_t magiclink_services_start(const magiclink_network_ops_t *ops) {
  if (server)
    return ESP_ERR_INVALID_STATE;
  if (ops)
    network = *ops;
  magiclink_fleet_start(ops);
  boot = ((uint64_t)esp_random() << 32) | esp_random();
  serial = 0;
  magiclink_dedup_init(&dedup_cache);
  mutation_route_count = 0;
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.core_id = MAGICLINK_WEB_CORE;
  cfg.server_port = 80;
  cfg.stack_size = 8192;
  cfg.uri_match_fn = httpd_uri_match_wildcard;
  /* API + OTA routes and SvelteKit's individually registered static chunks. */
  cfg.max_uri_handlers = 64;
  cfg.max_open_sockets = 7;
  /* Browsers retain idle HTTP sockets; async uploads are excluded from IDF LRU eviction. */
  cfg.lru_purge_enable = true;
  cfg.recv_wait_timeout = 1;
  cfg.send_wait_timeout = 1;
  cfg.keep_alive_enable = true;
  cfg.keep_alive_idle = 15;
  cfg.keep_alive_interval = 5;
  cfg.keep_alive_count = 3;
  esp_err_t e = httpd_start(&server, &cfg);
  if (e != ESP_OK)
    return e;
  if (xTaskCreatePinnedToCore(sampling_task, "ml_sampler", 6144, NULL, 4, &sampler_task_handle, MAGICLINK_WEB_CORE) !=
      pdPASS) {
    httpd_stop(server);
    server = NULL;
    return ESP_ERR_NO_MEM;
  }
  if (xTaskCreatePinnedToCore(flash_watch, "ml_flash_watch", 2048, NULL, 3, &flash_watch_handle, MAGICLINK_WEB_CORE) !=
      pdPASS) {
    vTaskDelete(sampler_task_handle);
    sampler_task_handle = NULL;
    httpd_stop(server);
    server = NULL;
    return ESP_ERR_NO_MEM;
  }
  if (xTaskCreatePinnedToCore(heartbeat_task, "ml_ws_keepalive", 2048, NULL, 3, &heartbeat_handle,
                              MAGICLINK_WEB_CORE) != pdPASS) {
    vTaskDelete(flash_watch_handle);
    vTaskDelete(sampler_task_handle);
    flash_watch_handle = sampler_task_handle = NULL;
    httpd_stop(server);
    server = NULL;
    return ESP_ERR_NO_MEM;
  }
  if (xTaskCreatePinnedToCore(rtt_task, "ml_rtt", 6144, NULL, 4, &rtt_task_handle, MAGICLINK_WEB_CORE) != pdPASS) {
    e = ESP_ERR_NO_MEM;
    goto fail;
  }
#define ADD(path, method, handler, ws)                                                                                 \
  do {                                                                                                                 \
    e = add(path, method, handler, ws);                                                                                \
    if (e != ESP_OK)                                                                                                   \
      goto fail;                                                                                                       \
  } while (0)
  ADD("/api/v1/stream", HTTP_GET, stream, true);
  ADD("/api/v1/capabilities", HTTP_GET, capabilities, false);
  ADD("/api/v1/status", HTTP_GET, status, false);
  ADD("/api/v1/network", HTTP_GET, network_get, false);
  ADD("/api/v1/network", HTTP_PUT, network_set, false);
  ADD("/api/v1/network/scan", HTTP_GET, network_scan, false);
  ADD("/api/v1/channels", HTTP_GET, channels, false);
  ADD("/api/v1/uart/0/config", HTTP_PUT, uart_config, false);
  ADD("/api/v1/rtt/config", HTTP_PUT, rtt_config, false);
  ADD("/api/v1/target/connect", HTTP_POST, target_action, false);
  ADD("/api/v1/target/disconnect", HTTP_POST, target_action, false);
  ADD("/api/v1/target/halt", HTTP_POST, target_action, false);
  ADD("/api/v1/target/resume", HTTP_POST, target_action, false);
  ADD("/api/v1/target/reset", HTTP_POST, target_action, false);
  ADD("/api/v1/memory/read", HTTP_POST, memory_read, false);
  ADD("/api/v1/samplers", HTTP_POST, sampler_create, false);
  ADD("/api/v1/samplers/*", HTTP_GET, sampler_item, false);
  ADD("/api/v1/samplers/*", HTTP_DELETE, sampler_item, false);
  ADD("/api/v1/flash/jobs", HTTP_POST, flash_create, false);
  ADD("/api/v1/flash/jobs/*", HTTP_PUT, flash_upload, false);
  ADD("/api/v1/jobs/*", HTTP_GET, flash_query, false);
  ADD("/api/v1/fleet", HTTP_GET, fleet_get, false);
  ADD("/api/v1/fleet/identity", HTTP_PUT, fleet_identity, false);
  ADD("/api/v1/fleet/lease", HTTP_POST, fleet_lease, false);
  ADD("/api/v1/fleet/lease", HTTP_DELETE, fleet_release, false);
#undef ADD
  return ESP_OK;
fail:
  if (rtt_task_handle) {
    vTaskDelete(rtt_task_handle);
    rtt_task_handle = NULL;
  }
  vTaskDelete(heartbeat_handle);
  heartbeat_handle = NULL;
  vTaskDelete(flash_watch_handle);
  flash_watch_handle = NULL;
  vTaskDelete(sampler_task_handle);
  sampler_task_handle = NULL;
  httpd_stop(server);
  server = NULL;
  return e;
}

httpd_handle_t magiclink_services_httpd(void) { return server; }
