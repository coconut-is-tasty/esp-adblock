/* lru.c - Pure C17 LRU eviction index. */
#include "lru.h"

int lru_find(lru_entry *entries, size_t n, uint64_t hash, uint16_t qtype,
             uint32_t now_ms) {
    if (!entries) return -1;
    for (size_t i = 0; i < n; i++) {
        lru_entry *e = &entries[i];
        if (!e->in_use) continue;
        /* expired? signed wrap-safe compare */
        if ((int32_t)(now_ms - e->expire_ms) >= 0) { e->in_use = 0; continue; }
        if (e->hash == hash && e->qtype == qtype) return (int)i;
    }
    return -1;
}

int lru_alloc(lru_entry *entries, size_t n, uint32_t now_ms) {
    if (!entries || n == 0) return -1;
    int victim = -1;
    for (size_t i = 0; i < n; i++) {
        lru_entry *e = &entries[i];
        if (!e->in_use) return (int)i;
        if ((int32_t)(now_ms - e->expire_ms) >= 0) { e->in_use = 0; return (int)i; }
        if (victim < 0 || e->last_used < entries[victim].last_used) victim = (int)i;
    }
    return victim;
}

void lru_touch(lru_entry *entries, size_t n, int idx, uint32_t now_ms) {
    if (!entries || idx < 0 || (size_t)idx >= n) return;
    entries[idx].last_used = now_ms;
}
