#pragma once
#include "cJSON.h"
#include "esp_err.h"
#include "magiclink_network.h"

esp_err_t magiclink_services_start(const magiclink_network_ops_t *ops);

#include "esp_http_server.h"
httpd_handle_t magiclink_services_httpd(void);
