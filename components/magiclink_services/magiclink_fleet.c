/* MagicLink fleet discovery: UDP broadcast signaling on port 42525.
 *
 * Protocol (text, one packet per datagram):
 *   beacon: MAGICLINK/1 BEACON boot=<hex16> dev=<hex16> car=<label> name=<hostname> ver=<ver> ip=<ip> tag=<free>
 *   query:  MAGICLINK/1 QUERY  boot=<hex16> dev=<hex16>
 *   reply:  MAGICLINK/1 REPLY  boot=<hex16> dev=<hex16> car=<label> name=<hostname> ver=<ver> ip=<ip> tag=<free>
 *
 * `boot` is a per-boot random id used for node expiry; `dev` is a stable id derived
 * from the Wi-Fi STA MAC; `car` is the persistent, user-assigned label (车号/名字)
 * stored in NVS. This makes a board identifiable across reboots and lets a PC/AI
 * pick exactly the car it is supposed to tune. */
#include "magiclink_fleet.h"

#include <arpa/inet.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs.h"

#define BEACON_MS 2000
#define TTL_US 9000000ULL
#define RX_MAX 320
#define LABEL_MAX 32
#define LEASE_DEFAULT_S 60
#define LEASE_MAX_S 600

static const char *TAG = "ml_fleet";

typedef struct {
  uint64_t boot;
  char dev[17];
  char car[LABEL_MAX];
  char name[32];
  char version[24];
  char ip[16];
  int64_t last_us;
} fleet_node_t;

static SemaphoreHandle_t s_lock;
static fleet_node_t s_nodes[MAGICLINK_FLEET_MAX_NODES];
static unsigned s_node_count;
static magiclink_network_ops_t s_network;
static uint64_t s_boot;
static bool s_started;
static int s_sock = -1;
static char s_self_name[32];
static char s_self_version[24];
static char s_self_car[LABEL_MAX];
static char s_self_dev[17];

/* Control lease: one client reserves this board while flashing/observing.
 * Separate mutex from the fleet list so status JSON is never blocked by a
 * long lease operation. */
static SemaphoreHandle_t s_lease_lock;
static char s_lease_owner[48];
static int64_t s_lease_until_us;

static uint64_t local_boot(void) {
  if (s_boot == 0)
    s_boot = ((uint64_t)esp_random() << 32) | esp_random();
  return s_boot;
}

static void encode_token(char *out, size_t out_len, const char *text) {
  size_t j = 0;
  for (size_t i = 0; text && text[i] && j + 1 < out_len; ++i) {
    char c = text[i];
    /* keep only token-safe characters; spaces would break key=value parsing */
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '=')
      c = '_';
    out[j++] = c;
  }
  out[j] = 0;
}

static void self_device_id(void) {
  if (s_self_dev[0])
    return;
  uint8_t mac[6] = {0};
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK) {
    /* stable: last three bytes are unique on a local fleet; full MAC for the id */
    snprintf(s_self_dev, sizeof(s_self_dev), "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  } else {
    snprintf(s_self_dev, sizeof(s_self_dev), "%016" PRIx64, local_boot());
  }
}

static void load_car_label(void) {
  s_self_car[0] = 0;
  nvs_handle_t handle;
  if (nvs_open("magiclink_fleet", NVS_READONLY, &handle) == ESP_OK) {
    size_t length = sizeof(s_self_car);
    if (nvs_get_str(handle, "car", s_self_car, &length) != ESP_OK)
      s_self_car[0] = 0;
    nvs_close(handle);
  }
}

esp_err_t magiclink_fleet_set_label(const char *label) {
  char token[LABEL_MAX];
  encode_token(token, sizeof(token), label ? label : "");
  nvs_handle_t handle;
  esp_err_t err = nvs_open("magiclink_fleet", NVS_READWRITE, &handle);
  if (err != ESP_OK)
    return err;
  err = nvs_set_str(handle, "car", token);
  if (err == ESP_OK)
    err = nvs_commit(handle);
  nvs_close(handle);
  if (err == ESP_OK) {
    snprintf(s_self_car, sizeof(s_self_car), "%s", token);
    ESP_LOGI(TAG, "car label set to '%s'", token);
  }
  return err;
}

static const char *self_ip(char *buffer, size_t length) {
  buffer[0] = 0;
  if (s_network.get) {
    cJSON *root = NULL;
    if (s_network.get(&root) == ESP_OK && root) {
      cJSON *sta = cJSON_GetObjectItemCaseSensitive(root, "sta");
      cJSON *ap = cJSON_GetObjectItemCaseSensitive(root, "ap");
      const char *ip = sta && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(sta, "connected"))
                           ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(sta, "ip"))
                           : NULL;
      if (!ip || !ip[0] || !strcmp(ip, "0.0.0.0"))
        ip = ap ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(ap, "ip")) : NULL;
      if (ip) {
        snprintf(buffer, length, "%s", ip);
        cJSON_Delete(root);
        return buffer;
      }
      cJSON_Delete(root);
    }
  }
  return buffer;
}

static void self_identity(char *name, size_t name_len) {
  const esp_app_desc_t *app = esp_app_get_description();
  snprintf(s_self_version, sizeof(s_self_version), "%.23s", app ? app->version : "unknown");
  encode_token(s_self_name, sizeof(s_self_name), app && app->project_name[0] ? app->project_name : "magiclink");
  snprintf(name, name_len, "%s", s_self_name);
}

static int parse_uint64(const char *text, uint64_t *out) {
  if (!text || !*text)
    return 0;
  char *end = NULL;
  unsigned long long value = strtoull(text, &end, 16);
  if (!end || *end)
    return 0;
  *out = value;
  return 1;
}

/* Field scanner over the space-separated key=value tail of a packet. */
static bool field(const char *line, const char *key, char *out, size_t out_len) {
  size_t key_len = strlen(key);
  const char *p = line;
  while ((p = strstr(p, key)) != NULL) {
    if ((p == line || p[-1] == ' ') && p[key_len] == '=') {
      p += key_len + 1;
      size_t j = 0;
      while (*p && *p != ' ' && j + 1 < out_len)
        out[j++] = *p++;
      out[j] = 0;
      return true;
    }
    p += key_len;
  }
  return false;
}

static void note_node(uint64_t boot, const char *dev, const char *car, const char *name, const char *version,
                      const char *ip) {
  if (boot == local_boot())
    return;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  int64_t now = esp_timer_get_time();
  for (unsigned i = 0; i < s_node_count; ++i) {
    if (s_nodes[i].boot == boot || (dev && *dev && !strcmp(s_nodes[i].dev, dev))) {
      s_nodes[i].boot = boot;
      snprintf(s_nodes[i].dev, sizeof(s_nodes[i].dev), "%s", dev ? dev : "");
      snprintf(s_nodes[i].car, sizeof(s_nodes[i].car), "%s", car ? car : "");
      snprintf(s_nodes[i].name, sizeof(s_nodes[i].name), "%s", name);
      snprintf(s_nodes[i].version, sizeof(s_nodes[i].version), "%s", version);
      snprintf(s_nodes[i].ip, sizeof(s_nodes[i].ip), "%s", ip);
      s_nodes[i].last_us = now;
      xSemaphoreGive(s_lock);
      return;
    }
  }
  if (s_node_count < MAGICLINK_FLEET_MAX_NODES) {
    fleet_node_t *n = &s_nodes[s_node_count++];
    memset(n, 0, sizeof(*n));
    n->boot = boot;
    snprintf(n->dev, sizeof(n->dev), "%s", dev ? dev : "");
    snprintf(n->car, sizeof(n->car), "%s", car ? car : "");
    snprintf(n->name, sizeof(n->name), "%s", name);
    snprintf(n->version, sizeof(n->version), "%s", version);
    snprintf(n->ip, sizeof(n->ip), "%s", ip);
    n->last_us = now;
  }
  xSemaphoreGive(s_lock);
}

static void prune_nodes(void) {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  int64_t now = esp_timer_get_time();
  unsigned out = 0;
  for (unsigned i = 0; i < s_node_count; ++i)
    if (now - s_nodes[i].last_us < (int64_t)TTL_US)
      s_nodes[out++] = s_nodes[i];
  s_node_count = out;
  xSemaphoreGive(s_lock);
}

static void send_packet(const char *format, ...) {
  if (s_sock < 0)
    return;
  char packet[RX_MAX];
  va_list args;
  va_start(args, format);
  vsnprintf(packet, sizeof(packet), format, args);
  va_end(args);
  struct sockaddr_in dest = {0};
  dest.sin_family = AF_INET;
  dest.sin_port = htons(MAGICLINK_FLEET_PORT);
  dest.sin_addr.s_addr = htonl(INADDR_BROADCAST);
  sendto(s_sock, packet, strlen(packet), 0, (struct sockaddr *)&dest, sizeof(dest));
}

static void send_beacon(void) {
  char ip[16], name[32];
  self_identity(name, sizeof(name));
  self_ip(ip, sizeof(ip));
  if (!ip[0])
    return;
  send_packet("MAGICLINK/1 BEACON boot=%016" PRIx64 " dev=%s car=%s name=%s ver=%s ip=%s tag=fleet", local_boot(),
              s_self_dev, s_self_car[0] ? s_self_car : "-", name, s_self_version, ip);
}

static void send_reply(uint64_t boot) {
  char ip[16], name[32];
  self_identity(name, sizeof(name));
  self_ip(ip, sizeof(ip));
  if (!ip[0])
    return;
  send_packet("MAGICLINK/1 REPLY boot=%016" PRIx64 " dev=%s car=%s name=%s ver=%s ip=%s tag=fleet", boot, s_self_dev,
              s_self_car[0] ? s_self_car : "-", name, s_self_version, ip);
}

static void fleet_rx(void) {
  char rx[RX_MAX];
  struct sockaddr_in src;
  socklen_t slen = sizeof(src);
  int len = recvfrom(s_sock, rx, sizeof(rx) - 1, 0, (struct sockaddr *)&src, &slen);
  if (len <= 0)
    return;
  rx[len] = 0;
  if (strncmp(rx, "MAGICLINK/1 ", 12) != 0)
    return;
  char boot_text[32], dev[17], car[LABEL_MAX], name[32], version[24], ip[16];
  const char *kind = rx + 12;
  if (strncmp(kind, "BEACON ", 7) != 0 && strncmp(kind, "REPLY ", 6) != 0 && strncmp(kind, "QUERY ", 6) != 0)
    return;
  if (!field(rx, "boot", boot_text, sizeof(boot_text)))
    return;
  uint64_t boot = 0;
  if (!parse_uint64(boot_text, &boot))
    return;
  if (!strncmp(kind, "QUERY ", 6)) {
    /* Answer any query from another board; also answer our own repeated query
     * after a reboot of the asker so it learns us immediately. */
    send_reply(boot);
    return;
  }
  if (!field(rx, "dev", dev, sizeof(dev)))
    dev[0] = 0;
  if (!field(rx, "car", car, sizeof(car)) || !strcmp(car, "-"))
    car[0] = 0;
  if (!field(rx, "name", name, sizeof(name)))
    snprintf(name, sizeof(name), "?");
  if (!field(rx, "ver", version, sizeof(version)))
    version[0] = 0;
  if (!field(rx, "ip", ip, sizeof(ip))) {
    char src_ip[16];
    inet_ntoa_r(src.sin_addr, src_ip, sizeof(src_ip));
    snprintf(ip, sizeof(ip), "%s", src_ip);
  }
  note_node(boot, dev, car, name, version, ip);
}

static void fleet_announce(void) {
  char query[128];
  snprintf(query, sizeof(query), "MAGICLINK/1 QUERY boot=%016" PRIx64 " dev=%s", local_boot(), s_self_dev);
  send_packet("%s", query);
  send_beacon();
}

static void fleet_task(void *arg) {
  (void)arg;
  int64_t last_beacon = 0, last_prune = 0;
  for (;;) {
    int64_t now = esp_timer_get_time();
    if (now - last_beacon >= (int64_t)BEACON_MS * 1000) {
      last_beacon = now;
      send_beacon();
    }
    if (now - last_prune >= 5000000) {
      last_prune = now;
      prune_nodes();
    }
    fd_set read_set;
    FD_ZERO(&read_set);
    FD_SET(s_sock, &read_set);
    struct timeval tv = {.tv_sec = 0, .tv_usec = 200000};
    if (select(s_sock + 1, &read_set, NULL, NULL, &tv) > 0)
      fleet_rx();
  }
}

void magiclink_fleet_start(const magiclink_network_ops_t *network) {
  if (s_started)
    return;
  s_started = true;
  if (network)
    s_network = *network;
  s_lock = xSemaphoreCreateMutex();
  s_lease_lock = xSemaphoreCreateMutex();
  if (!s_lock || !s_lease_lock)
    return;
  local_boot();
  s_self_version[0] = 0;
  s_self_name[0] = 0;
  self_device_id();
  load_car_label();
  s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
  if (s_sock < 0) {
    ESP_LOGW(TAG, "fleet socket failed: errno %d", errno);
    return;
  }
  int enable = 1;
  setsockopt(s_sock, SOL_SOCKET, SO_BROADCAST, &enable, sizeof(enable));
  int reuse = 1;
  setsockopt(s_sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
  struct sockaddr_in addr = {0};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(MAGICLINK_FLEET_PORT);
  if (bind(s_sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
    ESP_LOGW(TAG, "fleet bind failed: errno %d", errno);
    close(s_sock);
    s_sock = -1;
    return;
  }
  if (xTaskCreate(fleet_task, "ml_fleet", 4096, NULL, 3, NULL) != pdPASS) {
    close(s_sock);
    s_sock = -1;
    return;
  }
  fleet_announce();
  ESP_LOGI(TAG, "fleet discovery listening on udp/%u dev=%s car=%s", MAGICLINK_FLEET_PORT, s_self_dev,
           s_self_car[0] ? s_self_car : "-");
}

void magiclink_fleet_status_json(cJSON *out) {
  if (!out)
    return;
  if (!s_started || s_sock < 0) {
    cJSON_AddBoolToObject(out, "fleet", false);
    return;
  }
  cJSON *fleet = cJSON_AddObjectToObject(out, "fleet");
  if (!fleet)
    return;
  cJSON_AddNumberToObject(fleet, "port", MAGICLINK_FLEET_PORT);
  cJSON_AddBoolToObject(fleet, "active", true);
  char id[17];
  snprintf(id, sizeof(id), "%016" PRIx64, local_boot());
  cJSON_AddStringToObject(fleet, "boot_id", id);
  cJSON_AddStringToObject(fleet, "dev_id", s_self_dev);
  cJSON_AddStringToObject(fleet, "car", s_self_car);
  cJSON_AddNumberToObject(fleet, "count", s_node_count);
  cJSON *nodes = cJSON_AddArrayToObject(fleet, "nodes");
  xSemaphoreTake(s_lock, portMAX_DELAY);
  for (unsigned i = 0; i < s_node_count; ++i) {
    cJSON *item = cJSON_CreateObject();
    char boot[17];
    snprintf(boot, sizeof(boot), "%016" PRIx64, s_nodes[i].boot);
    cJSON_AddStringToObject(item, "boot_id", boot);
    cJSON_AddStringToObject(item, "dev_id", s_nodes[i].dev);
    cJSON_AddStringToObject(item, "car", s_nodes[i].car);
    cJSON_AddStringToObject(item, "name", s_nodes[i].name);
    cJSON_AddStringToObject(item, "version", s_nodes[i].version);
    cJSON_AddStringToObject(item, "ip", s_nodes[i].ip);
    cJSON_AddNumberToObject(item, "age_ms", (esp_timer_get_time() - s_nodes[i].last_us) / 1000);
    cJSON_AddItemToArray(nodes, item);
  }
  xSemaphoreGive(s_lock);
}

void magiclink_fleet_list_json(cJSON *out) {
  if (!out)
    return;
  cJSON *fleet = cJSON_AddObjectToObject(out, "fleet");
  if (!fleet)
    return;
  cJSON_AddNumberToObject(fleet, "port", MAGICLINK_FLEET_PORT);
  cJSON_AddBoolToObject(fleet, "active", s_started && s_sock >= 0);
  cJSON *self = cJSON_AddObjectToObject(fleet, "self");
  if (self) {
    char id[17];
    snprintf(id, sizeof(id), "%016" PRIx64, local_boot());
    cJSON_AddStringToObject(self, "boot_id", id);
    cJSON_AddStringToObject(self, "dev_id", s_self_dev);
    cJSON_AddStringToObject(self, "car", s_self_car);
    cJSON_AddStringToObject(self, "name", s_self_name);
    cJSON_AddStringToObject(self, "version", s_self_version);
    char ip[16];
    self_ip(ip, sizeof(ip));
    cJSON_AddStringToObject(self, "ip", ip);
  }
  cJSON *nodes = cJSON_AddArrayToObject(fleet, "nodes");
  cJSON_AddNumberToObject(fleet, "count", s_node_count);
  if (nodes) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (unsigned i = 0; i < s_node_count; ++i) {
      cJSON *item = cJSON_CreateObject();
      char boot[17];
      snprintf(boot, sizeof(boot), "%016" PRIx64, s_nodes[i].boot);
      cJSON_AddStringToObject(item, "boot_id", boot);
      cJSON_AddStringToObject(item, "dev_id", s_nodes[i].dev);
      cJSON_AddStringToObject(item, "car", s_nodes[i].car);
      cJSON_AddStringToObject(item, "name", s_nodes[i].name);
      cJSON_AddStringToObject(item, "version", s_nodes[i].version);
      cJSON_AddStringToObject(item, "ip", s_nodes[i].ip);
      cJSON_AddNumberToObject(item, "age_ms", (esp_timer_get_time() - s_nodes[i].last_us) / 1000);
      cJSON_AddItemToArray(nodes, item);
    }
    xSemaphoreGive(s_lock);
  }
}

esp_err_t magiclink_fleet_lease(const char *owner, unsigned seconds, cJSON **result) {
  if (!owner || !*owner || strlen(owner) >= sizeof(s_lease_owner))
    return ESP_ERR_INVALID_ARG;
  if (seconds == 0)
    seconds = LEASE_DEFAULT_S;
  if (seconds > LEASE_MAX_S)
    seconds = LEASE_MAX_S;
  xSemaphoreTake(s_lease_lock, portMAX_DELAY);
  int64_t now = esp_timer_get_time();
  bool held = s_lease_owner[0] && s_lease_until_us > now && strcmp(s_lease_owner, owner) != 0;
  if (held) {
    char previous[sizeof(s_lease_owner)];
    snprintf(previous, sizeof(previous), "%s", s_lease_owner);
    int64_t remaining_ms = (s_lease_until_us - now) / 1000;
    xSemaphoreGive(s_lease_lock);
    if (result) {
      *result = cJSON_CreateObject();
      cJSON_AddStringToObject(*result, "status", "busy");
      cJSON_AddStringToObject(*result, "holder", previous);
      cJSON_AddNumberToObject(*result, "remaining_ms", remaining_ms > 0 ? remaining_ms : 0);
    }
    return ESP_ERR_INVALID_STATE;
  }
  snprintf(s_lease_owner, sizeof(s_lease_owner), "%s", owner);
  s_lease_until_us = now + (int64_t)seconds * 1000000LL;
  xSemaphoreGive(s_lease_lock);
  if (result) {
    *result = cJSON_CreateObject();
    cJSON_AddStringToObject(*result, "status", "granted");
    cJSON_AddStringToObject(*result, "owner", owner);
    cJSON_AddNumberToObject(*result, "lease_seconds", seconds);
  }
  return ESP_OK;
}

esp_err_t magiclink_fleet_release(const char *owner, cJSON **result) {
  if (!owner || !*owner)
    return ESP_ERR_INVALID_ARG;
  xSemaphoreTake(s_lease_lock, portMAX_DELAY);
  bool owned = s_lease_owner[0] && !strcmp(s_lease_owner, owner);
  if (owned) {
    s_lease_owner[0] = 0;
    s_lease_until_us = 0;
  }
  xSemaphoreGive(s_lease_lock);
  if (result) {
    *result = cJSON_CreateObject();
    cJSON_AddStringToObject(*result, "status", owned ? "released" : "not_holder");
  }
  return owned ? ESP_OK : ESP_ERR_INVALID_STATE;
}

bool magiclink_fleet_lease_holder(char *owner, size_t owner_len) {
  if (!owner || owner_len == 0)
    return false;
  bool active = false;
  xSemaphoreTake(s_lease_lock, portMAX_DELAY);
  int64_t now = esp_timer_get_time();
  if (s_lease_owner[0] && s_lease_until_us > now) {
    snprintf(owner, owner_len, "%s", s_lease_owner);
    active = true;
  } else if (s_lease_owner[0] && s_lease_until_us <= now) {
    s_lease_owner[0] = 0;
    s_lease_until_us = 0;
  }
  xSemaphoreGive(s_lease_lock);
  return active;
}
