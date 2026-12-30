#include "magiclink_ota.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "magiclink_debug.h"
#include "psa/crypto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
#error "MagicLink OTA requires bootloader application rollback"
#endif
#define BUFFER_SIZE 4096
#define PREFIX_SIZE (sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t))
static portMUX_TYPE state_lock = portMUX_INITIALIZER_UNLOCKED;
static const char *state = "idle";
static size_t received, total;
static esp_err_t last_error;
static uint32_t boot_id;
static esp_timer_handle_t boot_timer;
static bool boot_ready;

typedef struct {
  httpd_req_t *request;
  uint64_t owner;
  const esp_partition_t *partition;
  uint8_t digest[32];
} upload_t;

static void hex(const uint8_t *bytes, size_t length, char *out) {
  for (size_t i = 0; i < length; ++i)
    sprintf(out + 2 * i, "%02x", bytes[i]);
}
static esp_err_t reply(httpd_req_t *req, const char *status, const char *body) {
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_sendstr(req, body);
}
static esp_err_t reject(httpd_req_t *req, const char *status, const char *body) {
  /* Let IDF discard the remaining body after sending the error. Returning
   * ESP_FAIL here closes a socket with unread data and can erase the response
   * with a TCP reset before the uploader receives the HTTP error. */
  httpd_resp_set_hdr(req, "Connection", "close");
  return reply(req, status, body);
}
static void update_state(const char *value, esp_err_t error) {
  portENTER_CRITICAL(&state_lock);
  state = value;
  last_error = error;
  portEXIT_CRITICAL(&state_lock);
}
static bool pending_verify(void) {
  esp_ota_img_states_t value;
  return esp_ota_get_state_partition(esp_ota_get_running_partition(), &value) == ESP_OK &&
         value == ESP_OTA_IMG_PENDING_VERIFY;
}
static esp_err_t query(httpd_req_t *req) {
  const esp_app_desc_t *app = esp_app_get_description();
  const esp_partition_t *running = esp_ota_get_running_partition();
  const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
  char build[65];
  hex(app->app_elf_sha256, 32, build);
  cJSON *out = cJSON_CreateObject();
  if (!out)
    return ESP_ERR_NO_MEM;
  portENTER_CRITICAL(&state_lock);
  const char *value = state;
  size_t done = received, size = total;
  esp_err_t failure = last_error;
  bool ready = boot_ready;
  portEXIT_CRITICAL(&state_lock);
  cJSON_AddStringToObject(out, "state", value);
  cJSON_AddStringToObject(out, "error", esp_err_to_name(failure));
  cJSON_AddNumberToObject(out, "received", done);
  cJSON_AddNumberToObject(out, "total", size);
  cJSON_AddNumberToObject(out, "boot_id", boot_id);
  cJSON_AddStringToObject(out, "version", app->version);
  cJSON_AddStringToObject(out, "build_id", build);
  cJSON_AddStringToObject(out, "partition", running->label);
  cJSON_AddNumberToObject(out, "capacity", next ? next->size : 0);
  cJSON_AddBoolToObject(out, "pending_verify", pending_verify());
  cJSON_AddBoolToObject(out, "ready", ready);
  cJSON_AddBoolToObject(out, "maintenance", magiclink_debug_maintenance_active());
  char *json = cJSON_PrintUnformatted(out);
  cJSON_Delete(out);
  if (!json)
    return ESP_ERR_NO_MEM;
  esp_err_t result = reply(req, "200 OK", json);
  free(json);
  return result;
}
static void upload_worker(void *context) {
  upload_t *job = context;
  httpd_req_t *req = job->request;
  esp_ota_handle_t handle = 0;
  bool opened = false;
  esp_err_t result = ESP_FAIL;
  psa_hash_operation_t hash = PSA_HASH_OPERATION_INIT;
  uint8_t *buffer = heap_caps_malloc(BUFFER_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  esp_app_desc_t incoming = {0};
  size_t done = 0;
  int64_t started = esp_timer_get_time(), last_data = started;
  if (!buffer) {
    result = ESP_ERR_NO_MEM;
    goto finish;
  }
  while (!magiclink_debug_operations_idle()) {
    if (esp_timer_get_time() - started > 5000000) {
      result = ESP_ERR_TIMEOUT;
      goto finish;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  if (psa_crypto_init() != PSA_SUCCESS || psa_hash_setup(&hash, PSA_ALG_SHA_256) != PSA_SUCCESS)
    goto finish;
  /* Read a complete header even when TCP splits it into tiny packets. */
  size_t prefix = 0;
  while (done < req->content_len) {
    if (!magiclink_debug_control_is_owner(MAGICLINK_OWNER_WS, job->owner)) {
      result = ESP_ERR_INVALID_STATE;
      goto finish;
    }
    int64_t now = esp_timer_get_time();
    if (now - last_data > 30000000 || now - started > 300000000) {
      result = ESP_ERR_TIMEOUT;
      goto finish;
    }
    size_t want = opened ? BUFFER_SIZE : PREFIX_SIZE - prefix;
    if (want > req->content_len - done)
      want = req->content_len - done;
    int n = httpd_req_recv(req, (char *)buffer + (opened ? 0 : prefix), want);
    if (n == HTTPD_SOCK_ERR_TIMEOUT)
      continue;
    if (n <= 0) {
      result = ESP_FAIL;
      goto finish;
    }
    last_data = esp_timer_get_time();
    done += n;
    if (!opened) {
      prefix += n;
      if (prefix < PREFIX_SIZE)
        continue;
      esp_image_header_t header;
      memcpy(&header, buffer, sizeof(header));
      memcpy(&incoming, buffer + sizeof(header) + sizeof(esp_image_segment_header_t), sizeof(incoming));
      if (header.magic != ESP_IMAGE_HEADER_MAGIC || incoming.magic_word != ESP_APP_DESC_MAGIC_WORD ||
          memcmp(incoming.project_name, esp_app_get_description()->project_name, sizeof(incoming.project_name))) {
        result = ESP_ERR_INVALID_ARG;
        goto finish;
      }
      result = esp_ota_begin(job->partition, OTA_WITH_SEQUENTIAL_WRITES, &handle);
      if (result != ESP_OK)
        goto finish;
      opened = true;
      n = prefix;
    }
    if (psa_hash_update(&hash, buffer, n) != PSA_SUCCESS) {
      result = ESP_FAIL;
      goto finish;
    }
    result = esp_ota_write(handle, buffer, n);
    if (result != ESP_OK)
      goto finish;
    portENTER_CRITICAL(&state_lock);
    received = done;
    portEXIT_CRITICAL(&state_lock);
  }
  uint8_t digest[32];
  size_t digest_size;
  if (psa_hash_finish(&hash, digest, sizeof(digest), &digest_size) != PSA_SUCCESS || digest_size != 32 ||
      memcmp(digest, job->digest, sizeof(digest))) {
    result = ESP_ERR_INVALID_CRC;
    goto finish;
  }
  update_state("validating", ESP_OK);
  result = esp_ota_end(handle);
  opened = false; /* esp_ota_end releases its handle on both success and failure. */
  if (result != ESP_OK)
    goto finish;
  if (!magiclink_debug_control_is_owner(MAGICLINK_OWNER_WS, job->owner)) {
    result = ESP_ERR_INVALID_STATE;
    goto finish;
  }
  result = esp_ota_set_boot_partition(job->partition);
finish:
  if (opened)
    esp_ota_abort(handle);
  psa_hash_abort(&hash);
  free(buffer);
  if (result == ESP_OK) {
    char build[65], response[160];
    hex(incoming.app_elf_sha256, 32, build);
    snprintf(response, sizeof(response), "{\"state\":\"rebooting\",\"build_id\":\"%s\"}", build);
    update_state("rebooting", ESP_OK);
    reply(req, "200 OK", response);
  } else {
    char response[128];
    snprintf(response, sizeof(response), "{\"error\":\"%s\"}", esp_err_to_name(result));
    update_state("failed", result);
    httpd_resp_set_hdr(req, "Connection", "close");
    reply(req, "422 Unprocessable Entity", response);
  }
  int socket = httpd_req_to_sockfd(req);
  httpd_handle_t server = req->handle;
  httpd_req_async_handler_complete(req);
  if (result != ESP_OK)
    httpd_sess_trigger_close(server, socket);
  free(job);
  if (result == ESP_OK) {
    /* Maintenance remains held even if the uploader disconnects after commit. */
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
  }
  magiclink_debug_maintenance_end();
  vTaskDelete(NULL);
}
static esp_err_t upload(httpd_req_t *req) {
  char owner_text[17], digest_text[65], type[40];
  uint64_t owner = 0;
  if (httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK ||
      strcmp(type, "application/octet-stream"))
    return reject(req, "400 Bad Request", "{\"error\":\"binary_body_required\"}");
  if (httpd_req_get_hdr_value_str(req, "X-MagicLink-Connection", owner_text, sizeof(owner_text)) != ESP_OK ||
      strlen(owner_text) != 16 || strspn(owner_text, "0123456789abcdefABCDEF") != 16)
    return reject(req, "409 Conflict", "{\"error\":\"control_required\"}");
  owner = strtoull(owner_text, NULL, 16);
  const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
  if (!next || req->content_len < PREFIX_SIZE || req->content_len > next->size)
    return reject(req, "413 Content Too Large", "{\"error\":\"invalid_image_size\"}");
  if (httpd_req_get_hdr_value_str(req, "X-MagicLink-SHA256", digest_text, sizeof(digest_text)) != ESP_OK ||
      strlen(digest_text) != 64 || strspn(digest_text, "0123456789abcdefABCDEF") != 64)
    return reject(req, "400 Bad Request", "{\"error\":\"sha256_required\"}");
  portENTER_CRITICAL(&state_lock);
  bool ready = boot_ready;
  portEXIT_CRITICAL(&state_lock);
  if (!ready || pending_verify())
    return reject(req, "409 Conflict", "{\"error\":\"boot_not_confirmed\"}");
  if (magiclink_debug_maintenance_begin(owner) != ESP_OK)
    return reject(req, "409 Conflict", "{\"error\":\"debug_busy_or_control_required\"}");
  upload_t *job = calloc(1, sizeof(*job));
  if (!job) {
    magiclink_debug_maintenance_end();
    return reject(req, "503 Service Unavailable", "{}");
  }
  job->owner = owner;
  job->partition = next;
  for (unsigned i = 0; i < 32; ++i) {
    char pair[3] = {digest_text[2 * i], digest_text[2 * i + 1], 0};
    job->digest[i] = strtoul(pair, NULL, 16);
  }
  if (httpd_req_async_handler_begin(req, &job->request) != ESP_OK) {
    free(job);
    magiclink_debug_maintenance_end();
    return reject(req, "503 Service Unavailable", "{}");
  }
  portENTER_CRITICAL(&state_lock);
  received = 0;
  total = req->content_len;
  state = "receiving";
  last_error = ESP_OK;
  portEXIT_CRITICAL(&state_lock);
  if (xTaskCreatePinnedToCore(upload_worker, "ml_ota", 8192, job, 5, NULL, 0) != pdPASS) {
    httpd_req_async_handler_complete(job->request);
    free(job);
    update_state("failed", ESP_ERR_NO_MEM);
    magiclink_debug_maintenance_end();
    return reject(req, "503 Service Unavailable", "{}");
  }
  return ESP_OK;
}
static void boot_expired(void *unused) {
  (void)unused;
  /* A pending image resets into bootloader rollback, even if app init stalled. */
  esp_restart();
}
esp_err_t magiclink_ota_boot_guard(void) {
  boot_id = esp_random();
  if (!pending_verify())
    return ESP_OK;
  esp_timer_create_args_t args = {.callback = boot_expired, .name = "ota_boot_guard"};
  esp_err_t err = esp_timer_create(&args, &boot_timer);
  return err == ESP_OK ? esp_timer_start_once(boot_timer, 30000000) : err;
}
static bool probe(const char *url) {
  esp_http_client_config_t config = {.url = url, .timeout_ms = 2000};
  esp_http_client_handle_t client = esp_http_client_init(&config);
  if (!client)
    return false;
  bool ok = esp_http_client_open(client, 0) == ESP_OK;
  if (ok) {
    esp_http_client_fetch_headers(client);
    char byte;
    ok = esp_http_client_get_status_code(client) == 200 && esp_http_client_read(client, &byte, 1) == 1;
  }
  esp_http_client_cleanup(client);
  return ok;
}
static void verify_boot(void *unused) {
  (void)unused;
  vTaskDelay(pdMS_TO_TICKS(5000));
  bool ok = probe("http://127.0.0.1/") && probe("http://127.0.0.1/api/v1/status");
  if (pending_verify()) {
    if (!ok || esp_ota_mark_app_valid_cancel_rollback() != ESP_OK) {
      esp_ota_mark_app_invalid_rollback_and_reboot();
      esp_restart();
    }
    if (boot_timer) {
      esp_timer_stop(boot_timer);
      esp_timer_delete(boot_timer);
      boot_timer = NULL;
    }
  }
  portENTER_CRITICAL(&state_lock);
  boot_ready = ok;
  portEXIT_CRITICAL(&state_lock);
  vTaskDelete(NULL);
}
esp_err_t magiclink_ota_ready(httpd_handle_t server) {
  const httpd_uri_t get = {.uri = "/api/v1/ota", .method = HTTP_GET, .handler = query};
  const httpd_uri_t put = {.uri = "/api/v1/ota", .method = HTTP_POST, .handler = upload};
  esp_err_t err = httpd_register_uri_handler(server, &get);
  if (err == ESP_OK)
    err = httpd_register_uri_handler(server, &put);
  if (err != ESP_OK)
    return err;
  return xTaskCreate(verify_boot, "ml_ota_verify", 6144, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
