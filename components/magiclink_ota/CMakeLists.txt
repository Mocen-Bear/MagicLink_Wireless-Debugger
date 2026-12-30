idf_component_register(SRCS "magiclink_ota.c" INCLUDE_DIRS "include" REQUIRES app_update esp_http_server esp_http_client esp_timer magiclink_debug mbedtls cjson)
