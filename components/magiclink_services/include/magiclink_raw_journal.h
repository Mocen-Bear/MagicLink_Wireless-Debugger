#ifndef MAGICLINK_RAW_JOURNAL_H
#define MAGICLINK_RAW_JOURNAL_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define MAGICLINK_RAW_JOURNAL_MAX 32
#define MAGICLINK_RAW_ID_HASH_SIZE 32
/* One journal per job; access must be serialized. Reserve BEFORE the first
 * write. An attempted segment is terminal on failure: fail the whole job and
 * never call reserve for that job again. ID hashes are SHA-256 of the exact
 * request header, separate from the segment's manifest body digest. */
typedef struct {
  uint8_t ids[MAGICLINK_RAW_JOURNAL_MAX][MAGICLINK_RAW_ID_HASH_SIZE];
  size_t count;
  size_t next_segment;
  bool in_flight, failed;
} magiclink_raw_journal_t;
typedef enum {
  MAGICLINK_RAW_NEW,
  MAGICLINK_RAW_DUPLICATE,
  MAGICLINK_RAW_BUSY,
  MAGICLINK_RAW_OUT_OF_ORDER,
  MAGICLINK_RAW_FULL,
  MAGICLINK_RAW_FAILED
} magiclink_raw_result_t;
static inline void magiclink_raw_journal_init(magiclink_raw_journal_t *j) { memset(j, 0, sizeof(*j)); }
static inline magiclink_raw_result_t magiclink_raw_reserve(magiclink_raw_journal_t *j, size_t segment_index,
                                                           const uint8_t id_hash[MAGICLINK_RAW_ID_HASH_SIZE]) {
  if (j->failed)
    return MAGICLINK_RAW_FAILED;
  for (size_t i = 0; i < j->count; i++)
    if (!memcmp(j->ids[i], id_hash, MAGICLINK_RAW_ID_HASH_SIZE))
      return MAGICLINK_RAW_DUPLICATE;
  if (j->in_flight)
    return MAGICLINK_RAW_BUSY;
  if (segment_index != j->next_segment)
    return MAGICLINK_RAW_OUT_OF_ORDER;
  if (j->count == MAGICLINK_RAW_JOURNAL_MAX)
    return MAGICLINK_RAW_FULL;
  memcpy(j->ids[j->count++], id_hash, MAGICLINK_RAW_ID_HASH_SIZE);
  j->in_flight = true;
  return MAGICLINK_RAW_NEW;
}
static inline void magiclink_raw_finish(magiclink_raw_journal_t *j, bool success) {
  if (!j->in_flight)
    return;
  j->in_flight = false;
  if (success)
    j->next_segment++;
  else
    j->failed = true;
}
#endif
