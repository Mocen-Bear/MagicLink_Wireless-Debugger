#include "esp_log.h"
#include "mdns.h"
#include <stdio.h>
#include <string.h>
#include "magiclink_debug.h"
#include "magiclink_network.h"
#include "magiclink_ota.h"
#include "magiclink_services.h"
#include "magiclink_web.h"
#include "nvs_flash.h"

/* mDNS discovery for a fleet: every board publishes its own host name
 * magiclink-<device_id>.local (e.g. http://magiclink-f7840c.local/) so an
 * agent can pick the exact board on the SoftAP or on the shared field router.
 * magiclink.local stays available on the SoftAP for the one-board case; the
 * host name follows the board id and never collides between boards. */
static void publish_board_mdns(const char *device_id, void *sta_netif) {
  (void)device_id;
  (void)sta_netif;
  const char *host = magiclink_network_mdns_name();
  if (host == NULL || host[0] == '\0')
    return;
  /* Host name without ".local": mDNS appends the domain itself. */
  char hostname[40];
  snprintf(hostname, sizeof(hostname), "%s", host);
  char *dot = strstr(hostname, ".local");
  if (dot != NULL)
    *dot = '\0';
  esp_err_t err = mdns_hostname_set(hostname);
  if (err == ESP_OK)
    err = mdns_instance_name_set("MagicLink");
  ESP_LOGI("magiclink", "mDNS hostname %s ready (%s)", host, esp_err_to_name(err));
}

void app_main(void) {
  ESP_ERROR_CHECK(magiclink_ota_boot_guard());
  /* Never erase saved Wi-Fi credentials implicitly on an NVS error. */
  ESP_ERROR_CHECK(nvs_flash_init());
  magiclink_network_set_mdns_hook(publish_board_mdns);
  ESP_ERROR_CHECK(magiclink_network_init());
  /* SoftAP discovery: every client connected to this board's hotspot can open
   * http://magiclink-<device_id>.local/ as well as http://magiclink.local/.
   * The STA hook re-publishes the same name whenever the board joins the
   * field router, so the router LAN resolves the same per-board name. */
  esp_err_t mdns_err = mdns_init();
  if (mdns_err == ESP_OK) {
    publish_board_mdns(magiclink_network_device_id(), NULL);
  } else {
    ESP_LOGW("magiclink", "mDNS init failed: %s", esp_err_to_name(mdns_err));
  }
  ESP_ERROR_CHECK(magiclink_debug_init());
  const magiclink_network_ops_t network = {
      .get = magiclink_network_get,
      .scan = magiclink_network_scan,
      .set = magiclink_network_set,
  };
  ESP_ERROR_CHECK(magiclink_services_start(&network));
  ESP_ERROR_CHECK(magiclink_web_register(magiclink_services_httpd()));
  ESP_ERROR_CHECK(magiclink_ota_ready(magiclink_services_httpd()));
  ESP_LOGI("magiclink", "HTTP/WS port 80 ready; hardware pins require explicit configuration");
  ESP_LOGI("magiclink", "DEMO BUILD: dual-board ITERATION TEST mark=ota-test-2026-12-28");
}
