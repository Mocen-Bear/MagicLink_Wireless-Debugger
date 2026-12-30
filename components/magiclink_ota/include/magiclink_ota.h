#pragma once
#include "esp_http_server.h"
/* Call before application initialization, then ready after all routes exist. */
esp_err_t magiclink_ota_boot_guard(void);
esp_err_t magiclink_ota_ready(httpd_handle_t server);
