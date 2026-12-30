#pragma once

#include "cJSON.h"
#include "esp_err.h"

/* Hook called with the upper-case board id and the STA netif (may be NULL
 * when the board only runs its SoftAP) after startup and on every STA IP
 * acquisition. Lets main.c publish the per-board mDNS name. Set before
 * magiclink_network_init(). */
typedef void (*magiclink_network_mdns_hook_t)(const char *device_id, void *sta_netif);
void magiclink_network_set_mdns_hook(magiclink_network_mdns_hook_t hook);
/* Upper-case board id (MAC last 3 bytes), e.g. "F7840C". Never NULL. */
const char *magiclink_network_device_id(void);
/* Discoverable names derived from the board id, e.g. "magiclink-f7840c.local"
 * and "magiclink-f7840c.lan". Never NULL after init. */
const char *magiclink_network_mdns_name(void);
const char *magiclink_network_lan_name(void);

/* Call after nvs_flash_init(). Returned JSON belongs to the caller. */
esp_err_t magiclink_network_init(void);
esp_err_t magiclink_network_get(cJSON **result);
esp_err_t magiclink_network_scan(cJSON **result);
/* Validates and queues a change. Application is deferred so HTTP can reply. */
esp_err_t magiclink_network_set(const cJSON *body);
esp_err_t magiclink_network_restore_defaults(void);

typedef struct {
  esp_err_t (*get)(cJSON **result);
  esp_err_t (*scan)(cJSON **result);
  esp_err_t (*set)(const cJSON *body);
} magiclink_network_ops_t;
