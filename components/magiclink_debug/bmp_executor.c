/* Synchronous bounded dispatch: caller buffers remain valid until completion. */
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "magiclink_debug.h"
#include "magiclink_execution.h"
#if CONFIG_FREERTOS_UNICORE
#error "MagicLink requires two cores: Web on CPU0, BMP on CPU1"
#endif
typedef struct {
  magiclink_bmp_call_t call;
  void *context;
  SemaphoreHandle_t done;
} request_t;
static QueueHandle_t requests;
static void worker(void *unused) {
  (void)unused;
  ESP_LOGI("ml_bmp", "executor running on CPU%d", xPortGetCoreID());
  for (;;) {
    request_t *request;
    if (xQueueReceive(requests, &request, portMAX_DELAY) == pdTRUE) {
      request->call(request->context);
      xSemaphoreGive(request->done);
    }
  }
}
esp_err_t magiclink_bmp_executor_init(void) {
  if (requests)
    return ESP_OK;
  requests = xQueueCreate(4, sizeof(request_t *));
  if (!requests)
    return ESP_ERR_NO_MEM;
  if (xTaskCreatePinnedToCore(worker, "ml_bmp_api", 8192, NULL, 5, NULL, MAGICLINK_BMP_CORE) != pdPASS) {
    vQueueDelete(requests);
    requests = NULL;
    return ESP_ERR_NO_MEM;
  }
  return ESP_OK;
}
static esp_err_t execute_admitted(magiclink_bmp_call_t call, void *context) {
  if (!requests)
    return ESP_ERR_INVALID_STATE;
  if (xPortGetCoreID() == MAGICLINK_BMP_CORE) {
    call(context);
    return ESP_OK;
  }
  StaticSemaphore_t storage;
  request_t request = {call, context, xSemaphoreCreateBinaryStatic(&storage)};
  request_t *pointer = &request;
  if (xQueueSend(requests, &pointer, portMAX_DELAY) != pdTRUE) {
    vSemaphoreDelete(request.done);
    return ESP_FAIL;
  }
  xSemaphoreTake(request.done, portMAX_DELAY);
  vSemaphoreDelete(request.done);
  return ESP_OK;
}

esp_err_t magiclink_bmp_execute(magiclink_bmp_call_t call, void *context) {
  if (!magiclink_debug_operation_begin())
    return ESP_ERR_INVALID_STATE;
  esp_err_t result = execute_admitted(call, context);
  magiclink_debug_operation_end();
  return result;
}
