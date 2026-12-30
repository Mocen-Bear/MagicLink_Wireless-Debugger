/* Minimal DNS responder on the SoftAP interface (UDP 53).
 *
 * Connected clients receive 192.168.4.1 as their DNS server via DHCP, so any
 * query for a MagicLink host name is answered with the SoftAP's own IP
 * address. Accepted names:
 *   - magiclink-f7840c.lan  (magiclink-<device_id>, per board, primary)
 *   - magiclink.lan         (generic, backward compatible)
 *   - f7840c.lan            (bare device id)
 * Clients can also always use http://192.168.4.1/ directly. */
#include "dns_redirect.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#define MAGICLINK_DNS_HOST "magiclink.lan"
#define DNS_PORT 53
#define DNS_MAX_LEN 256

#define OPCODE_MASK 0x7800
#define QR_FLAG 0x8000
#define QD_TYPE_A 0x0001
#define ANS_TTL_SEC 300

static const char *TAG = "ml_dns";

typedef struct __attribute__((__packed__)) {
  uint16_t id;
  uint16_t flags;
  uint16_t qd_count;
  uint16_t an_count;
  uint16_t ns_count;
  uint16_t ar_count;
} dns_header_t;

typedef struct __attribute__((__packed__)) {
  uint16_t ptr_offset;
  uint16_t type;
  uint16_t class;
  uint32_t ttl;
  uint16_t addr_len;
  uint32_t ip_addr;
} dns_answer_t;

static esp_ip4_addr_t s_answer_ip;
static bool s_started;
static char s_host_device[32]; /* magiclink-<device_id>.lan */
static char s_host_bare[16]; /* <device_id>.lan */

static char *parse_dns_name(char *raw_name, char *parsed_name, size_t max_len) {
  char *label = raw_name;
  char *name_itr = parsed_name;
  int name_len = 0;

  do {
    int sub_len = (unsigned char)*label;
    if (sub_len == 0 || sub_len > 63)
      return NULL;
    name_len += sub_len + 1;
    if (name_len > (int)max_len)
      return NULL;
    memcpy(name_itr, label + 1, sub_len);
    name_itr[sub_len] = '.';
    name_itr += sub_len + 1;
    label += sub_len + 1;
  } while (*label != 0);

  parsed_name[name_len - 1] = '\0';
  return label + 1;
}

/* True when the queried name is one we answer for this board: the per-board
 * name magiclink-<device_id>.lan, the generic magiclink.lan, or the bare
 * <device_id>.lan. Comparison is case-insensitive. */
static bool host_matches(const char *name) {
  if (strcasecmp(name, MAGICLINK_DNS_HOST) == 0)
    return true;
  if (s_host_device[0] != '\0' && strcasecmp(name, s_host_device) == 0)
    return true;
  if (s_host_bare[0] != '\0' && strcasecmp(name, s_host_bare) == 0)
    return true;
  return false;
}

/* Build a reply in place: echo the request, flip the QR bit and append one A
 * record for each A question that matches a MagicLink host name. Returns 0 when
 * the packet is not a standard A query we can answer, otherwise the length of
 * the reply. */
static int build_reply(char *req, int req_len, char *reply, int reply_max, esp_ip4_addr_t ip) {
  if (req_len < (int)sizeof(dns_header_t) || req_len > reply_max)
    return 0;
  memcpy(reply, req, req_len);

  dns_header_t *header = (dns_header_t *)reply;
  if ((ntohs(header->flags) & 0x7800) != 0)
    return 0;
  uint16_t qd_count = ntohs(header->qd_count);
  if (qd_count == 0 || qd_count > 4)
    return 0;

  header->flags = htons(ntohs(header->flags) | 0x8000);
  header->an_count = 0;

  int reply_len = req_len;
  char *ans_ptr = reply + req_len;
  char *qd_ptr = reply + sizeof(dns_header_t);
  uint16_t answered = 0;
  char name[128];

  for (int i = 0; i < qd_count; i++) {
    char *end = parse_dns_name(qd_ptr, name, sizeof(name));
    if (end == NULL)
      return 0;
    uint16_t qtype = ntohs(*(uint16_t *)end);
    uint16_t qclass = ntohs(*(uint16_t *)(end + 2));
    qd_ptr = end + 4;

    if (qtype != QD_TYPE_A || qclass != 1)
      continue;
    if (!host_matches(name))
      continue;
    if (reply_len + (int)sizeof(dns_answer_t) > reply_max)
      return 0;

    dns_answer_t *ans = (dns_answer_t *)ans_ptr;
    ans->ptr_offset = htons(0xC000 | (uint16_t)((end - 4) - reply));
    ans->type = htons(QD_TYPE_A);
    ans->class = htons(1);
    ans->ttl = htonl(ANS_TTL_SEC);
    ans->addr_len = htons(4);
    ans->ip_addr = ip.addr;
    ans_ptr += sizeof(dns_answer_t);
    reply_len += sizeof(dns_answer_t);
    answered++;
  }

  if (answered == 0)
    return 0;
  header->an_count = htons(answered);
  return reply_len;
}

static void dns_task(void *arg) {
  (void)arg;
  char rx[128];
  char reply[DNS_MAX_LEN];

  int sock = -1;
  for (;;) {
    /* Retry only while no socket exists: a second bind on udp/53 fails with
     * EADDRINUSE (errno 112) and must not leak sockets or spin forever. */
    if (sock < 0) {
      sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
      if (sock < 0) {
        ESP_LOGW(TAG, "DNS socket create failed: errno %d", errno);
        vTaskDelay(pdMS_TO_TICKS(2000));
        continue;
      }
      struct sockaddr_in addr = {0};
      addr.sin_family = AF_INET;
      addr.sin_addr.s_addr = htonl(INADDR_ANY);
      addr.sin_port = htons(DNS_PORT);
      if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ESP_LOGW(TAG, "DNS bind failed: errno %d", errno);
        close(sock);
        sock = -1;
        vTaskDelay(pdMS_TO_TICKS(2000));
        continue;
      }
      ESP_LOGI(TAG, "DNS redirect server listening on udp/%d", DNS_PORT);
    }

    struct sockaddr_in src;
    socklen_t slen = sizeof(src);
    int len = recvfrom(sock, rx, sizeof(rx) - 1, 0, (struct sockaddr *)&src, &slen);
    if (len <= 0) {
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    int rlen = build_reply(rx, len, reply, sizeof(reply), s_answer_ip);
    if (rlen > 0)
      sendto(sock, reply, rlen, 0, (struct sockaddr *)&src, slen);
  }
}

void magiclink_dns_server_start(esp_netif_t *ap_netif, const char *device_id) {
  /* Build the accepted host names once. device_id is the 6-char uppercase
   * hex MAC suffix, e.g. F7840C, so the per-board names are
   * magiclink-f7840c.lan and f7840c.lan. */
  if (device_id != NULL && device_id[0] != '\0' && s_host_device[0] == '\0') {
    char lower[8] = {0};
    size_t i = 0;
    for (; device_id[i] != '\0' && i < sizeof(lower) - 1; i++)
      lower[i] = (char)tolower((unsigned char)device_id[i]);
    snprintf(s_host_bare, sizeof(s_host_bare), "%s.lan", lower);
    snprintf(s_host_device, sizeof(s_host_device), "magiclink-%s.lan", lower);
  }
  if (ap_netif != NULL) {
    esp_netif_ip_info_t info = {0};
    if (esp_netif_get_ip_info(ap_netif, &info) == ESP_OK)
      s_answer_ip = info.ip;
  }
  if (s_answer_ip.addr == 0)
    s_answer_ip.addr = ESP_IP4TOADDR(192, 168, 4, 1);

  /* Tell DHCP clients to use the SoftAP address as their DNS server. */
  if (ap_netif != NULL) {
    esp_netif_dns_info_t dns_info = {0};
    dns_info.ip.type = ESP_IPADDR_TYPE_V4;
    dns_info.ip.u_addr.ip4 = s_answer_ip;
    esp_netif_dhcps_option(ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER,
                           &dns_info, sizeof(dns_info));
  }

  if (s_started)
    return;
  s_started = true;
  xTaskCreate(dns_task, "ml_dns", 4096, NULL, 3, NULL);
}
