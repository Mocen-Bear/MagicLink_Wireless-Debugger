#ifndef MAGICLINK_DEDUP_H
#define MAGICLINK_DEDUP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MAGICLINK_DEDUP_SLOTS 8
#define MAGICLINK_DEDUP_WINDOW_MS 60000ULL
#define MAGICLINK_DEDUP_RESPONSE_MAX 512
#define MAGICLINK_DEDUP_KEY_MAX 64
#define MAGICLINK_DEDUP_DIGEST_SIZE 32

/* Callers must serialize all access, including use of replay pointers. The
 * digest must cover the method, path and exact body with unambiguous framing.
 * Authorize the current control connection before reserve, including replays. */
typedef struct {
  char connection[MAGICLINK_DEDUP_KEY_MAX + 1];
  char request[MAGICLINK_DEDUP_KEY_MAX + 1];
  uint8_t digest[MAGICLINK_DEDUP_DIGEST_SIZE];
  uint64_t completed_ms;
  int status;
  size_t response_len;
  char response[MAGICLINK_DEDUP_RESPONSE_MAX];
  bool used, in_flight, closed;
} magiclink_dedup_entry_t;
typedef struct {
  magiclink_dedup_entry_t entries[MAGICLINK_DEDUP_SLOTS];
} magiclink_dedup_t;
typedef enum {
  MAGICLINK_DEDUP_NEW,
  MAGICLINK_DEDUP_REPLAY,
  MAGICLINK_DEDUP_CONFLICT,
  MAGICLINK_DEDUP_IN_FLIGHT,
  MAGICLINK_DEDUP_FULL,
  MAGICLINK_DEDUP_INVALID
} magiclink_dedup_result_t;

void magiclink_dedup_init(magiclink_dedup_t *cache);
magiclink_dedup_result_t magiclink_dedup_reserve(magiclink_dedup_t *cache, const char *connection, const char *request,
                                                 const uint8_t digest[MAGICLINK_DEDUP_DIGEST_SIZE], uint64_t now_ms,
                                                 magiclink_dedup_entry_t **entry);
/* Oversize responses return false and leave reservation pinned; caller must
 * subsequently complete with a bounded terminal error, never re-execute. */
bool magiclink_dedup_complete(magiclink_dedup_entry_t *entry, int status, const void *response, size_t response_len,
                              uint64_t now_ms);
void magiclink_dedup_close(magiclink_dedup_t *cache, const char *connection);
#endif
