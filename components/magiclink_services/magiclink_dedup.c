#include "magiclink_dedup.h"
#include <string.h>

static bool valid_key(const char *key) {
  if (!key || !*key)
    return false;
  size_t n = 0;
  while (n <= MAGICLINK_DEDUP_KEY_MAX && key[n])
    n++;
  return n <= MAGICLINK_DEDUP_KEY_MAX;
}
void magiclink_dedup_init(magiclink_dedup_t *cache) { memset(cache, 0, sizeof(*cache)); }
magiclink_dedup_result_t magiclink_dedup_reserve(magiclink_dedup_t *cache, const char *connection, const char *request,
                                                 const uint8_t digest[MAGICLINK_DEDUP_DIGEST_SIZE], uint64_t now_ms,
                                                 magiclink_dedup_entry_t **entry) {
  if (entry)
    *entry = NULL;
  if (!cache || !entry || !digest || !valid_key(connection) || !valid_key(request))
    return MAGICLINK_DEDUP_INVALID;
  magiclink_dedup_entry_t *free_slot = NULL;
  for (size_t i = 0; i < MAGICLINK_DEDUP_SLOTS; ++i) {
    magiclink_dedup_entry_t *e = &cache->entries[i];
    if (e->used && !e->in_flight && now_ms >= e->completed_ms && now_ms - e->completed_ms >= MAGICLINK_DEDUP_WINDOW_MS)
      memset(e, 0, sizeof(*e));
    if (!e->used) {
      if (!free_slot)
        free_slot = e;
      continue;
    }
    if (!strcmp(e->connection, connection) && !strcmp(e->request, request)) {
      if (memcmp(e->digest, digest, MAGICLINK_DEDUP_DIGEST_SIZE))
        return MAGICLINK_DEDUP_CONFLICT;
      *entry = e;
      return e->in_flight ? MAGICLINK_DEDUP_IN_FLIGHT : MAGICLINK_DEDUP_REPLAY;
    }
  }
  if (!free_slot)
    return MAGICLINK_DEDUP_FULL;
  memset(free_slot, 0, sizeof(*free_slot));
  strcpy(free_slot->connection, connection);
  strcpy(free_slot->request, request);
  memcpy(free_slot->digest, digest, MAGICLINK_DEDUP_DIGEST_SIZE);
  free_slot->used = free_slot->in_flight = true;
  *entry = free_slot;
  return MAGICLINK_DEDUP_NEW;
}
bool magiclink_dedup_complete(magiclink_dedup_entry_t *entry, int status, const void *response, size_t response_len,
                              uint64_t now_ms) {
  if (!entry || !entry->used || !entry->in_flight || response_len > MAGICLINK_DEDUP_RESPONSE_MAX ||
      (response_len && !response))
    return false;
  if (entry->closed) {
    memset(entry, 0, sizeof(*entry));
    return true;
  }
  if (response_len)
    memcpy(entry->response, response, response_len);
  entry->response_len = response_len;
  entry->status = status;
  entry->completed_ms = now_ms;
  entry->in_flight = false;
  return true;
}
void magiclink_dedup_close(magiclink_dedup_t *cache, const char *connection) {
  if (!cache || !connection)
    return;
  for (size_t i = 0; i < MAGICLINK_DEDUP_SLOTS; ++i) {
    magiclink_dedup_entry_t *e = &cache->entries[i];
    if (e->used && !strcmp(e->connection, connection)) {
      if (e->in_flight)
        e->closed = true;
      else
        memset(e, 0, sizeof(*e));
    }
  }
}
