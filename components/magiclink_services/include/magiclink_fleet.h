#pragma once

#include "cJSON.h"
#include "esp_err.h"
#include "magiclink_network.h"

/* UDP 42525 fleet signaling: beacons + one-shot query/response.
 *
 * Boards in the same L2 segment (same Wi-Fi AP or SoftAP client subnet) see each
 * other without any broker. A station-mode board (joined to a shared router)
 * answers queries and advertises itself on the broadcast domain.
 *
 * Identity: every board has a persistent label (`car=`, stored in NVS
 * namespace "magiclink_fleet") and a stable device id derived from the Wi-Fi
 * STA MAC (`dev=<hex16>`), so a driving team can pick a specific car even
 * after reboot. `boot` remains the per-boot random id used for node expiry. */
#define MAGICLINK_FLEET_PORT 42525u
#define MAGICLINK_FLEET_MAX_NODES 32u
#define MAGICLINK_FLEET_LABEL_MAX 32u

void magiclink_fleet_start(const magiclink_network_ops_t *network);

/* Appends the live fleet snapshot to status JSON (used by GET /api/v1/status). */
void magiclink_fleet_status_json(cJSON *out);

/* Persistent car label ("车号" / "car"). Returns ESP_OK when stored. */
esp_err_t magiclink_fleet_set_label(const char *label);

/* Fleet-scoped JSON view for /api/v1/fleet (list + self identity). */
void magiclink_fleet_list_json(cJSON *out);

/* Control lease: lets one client reserve a specific board before running
 * flash/observe/debug, so two people do not compete for the same car.
 * owner is an opaque token; lease_seconds 5..600 (default 60). */
esp_err_t magiclink_fleet_lease(const char *owner, unsigned seconds, cJSON **result);
esp_err_t magiclink_fleet_release(const char *owner, cJSON **result);
bool magiclink_fleet_lease_holder(char *owner, size_t owner_len);
