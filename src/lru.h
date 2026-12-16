/*
 * lru.h - Pure C17 LRU index (host-testable). No esp/Arduino includes.
 *
 * Maintains a small array of {hash, qtype, in_use, expire_ms, last_used} entries
 * and provides find / alloc / expire helpers. The DNS server owns the raw
 * response bytes; this module owns the eviction policy so it can be tested on
 * the host (and behaves identically in PSRAM or SRAM).
 */
#ifndef ESPHOLE_LRU_H
#define ESPHOLE_LRU_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint64_t hash;
    uint16_t qtype;
    uint32_t expire_ms;
    uint32_t last_used;
    uint8_t in_use;
} lru_entry;

/* Find an entry matching (hash, qtype) that has not expired at `now_ms`.
 * Expired entries encountered are marked unused. Returns index or -1. */
int lru_find(lru_entry *entries, size_t n, uint64_t hash, uint16_t qtype,
             uint32_t now_ms);

/* Allocate a slot: first free slot, else the least-recently-used entry.
 * Returns index, or -1 if n == 0. Does not mark in_use (caller does). */
int lru_alloc(lru_entry *entries, size_t n, uint32_t now_ms);

/* Mark entry at `idx` as used/refreshed. */
void lru_touch(lru_entry *entries, size_t n, int idx, uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_LRU_H */
