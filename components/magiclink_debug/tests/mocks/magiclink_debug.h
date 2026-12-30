#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_ARG 1
#define ESP_ERR_INVALID_STATE 2
#define ESP_ERR_NOT_SUPPORTED 3
typedef struct { bool backend_available; bool target_connected; uint32_t target_epoch; } magiclink_debug_status_t;
magiclink_debug_status_t magiclink_debug_status(void);
