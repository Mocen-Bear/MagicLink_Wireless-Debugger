#pragma once

#include "esp_err.h"
#include "esp_netif.h"

/* Start a tiny DNS responder on UDP/53 that answers the UI host names with the
 * SoftAP's IP: the per-board name (e.g. magiclink-f7840c.lan), the generic
 * magiclink.lan, and the per-board host <board_id>.lan. Also points the SoftAP
 * DHCP server's DNS option at the board so connected clients use it
 * automatically. Safe to call once after AP start. */
void magiclink_dns_server_start(esp_netif_t *ap_netif, const char *device_id);
