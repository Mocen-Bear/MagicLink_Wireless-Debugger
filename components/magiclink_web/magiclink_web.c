#include "magiclink_web.h"
static esp_err_t registration_result;
static esp_err_t register_checked(httpd_handle_t server, const httpd_uri_t *route) {
  esp_err_t result = httpd_register_uri_handler(server, route);
  if (result != ESP_OK)
    registration_result = result;
  return result;
}
#define httpd_register_uri_handler register_checked
#include "svelteesp32.h"
#undef httpd_register_uri_handler
esp_err_t magiclink_web_register(httpd_handle_t server) {
  registration_result = ESP_OK;
  initSvelteStaticFiles(server);
  return registration_result;
}
