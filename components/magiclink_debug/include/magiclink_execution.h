#pragma once
#include "esp_err.h"
#define MAGICLINK_WEB_CORE 0
#define MAGICLINK_BMP_CORE 1
#ifdef ESP_PLATFORM
typedef void (*magiclink_bmp_call_t)(void *);
esp_err_t magiclink_bmp_executor_init(void);
esp_err_t magiclink_bmp_execute(magiclink_bmp_call_t call, void *context);
#endif
