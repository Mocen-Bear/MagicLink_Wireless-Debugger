idf_component_register(SRCS "magiclink_network.c" "dns_redirect.c" INCLUDE_DIRS "include"
    REQUIRES esp_wifi esp_netif esp_event nvs_flash cjson esp_system lwip)
