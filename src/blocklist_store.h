/*
 * blocklist_store.h - Device glue for the "blocks" partition (Arduino / esp_*).
 *
 * Maps the blocklist partition with
 * esp_partition_mmap(ESP_PARTITION_MMAP_DATA). All lookups go through
 * blocklist_store_lookup_suffix(), which takes the same mutex used by the (M3)
 * flash-write path. That guarantees a lookup never dereferences a pointer
 * during munmap -> erase -> write -> mmap.
 */
#ifndef ESPHOLE_BLOCKLIST_STORE_H
#define ESPHOLE_BLOCKLIST_STORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Returns true if the "blocks" partition was found, validated and mapped. */
int blocklist_store_init(void);

/* Number of hashes available for binary search (0 if none mapped). */
uint32_t blocklist_store_count(void);

/* Size of this board's "blocks" partition in bytes. Uses the runtime
 * partition table when available, falling back to board_config. */
uint32_t blocklist_store_capacity(void);

/* True if the (already normalized, lowercase) name matches a blocked suffix. */
int blocklist_store_lookup_suffix(const char *norm_name);

/* Replace the in-RAM fallback list (used by the M1 small embedded list). */
void blocklist_store_set_emulated(const uint64_t *sorted_hashes, size_t count);

/*
 * Header-first streaming upload (M8c). The HTTP layer validates the first 16
 * bytes with flash_upload_header() *before* calling begin, so a bad header
 * never touches flash.
 *
 *   begin()  - takes the lookup mutex, unmaps "blocks", erases only
 *              ceil(content_len / 4096) sectors, resets the 4 KB staging
 *              stream. Returns 0 on success.
 *   write()  - appends network bytes; flushes full 4 KB chunks to flash with
 *              the watchdog fed and a yield per chunk.
 *   finish() - flushes the final tail, re-mmaps, re-validates and asserts the
 *              hash count matches expected_count; releases the mutex. On any
 *              failure the partial table is invalidated first (the old list
 *              was already erased at begin).
 *   abort()  - invalidates any partial table (erases the header sector if a
 *              chunk was written), re-mmaps, releases the mutex.
 *
 * The lookup mutex is held from begin() to finish()/abort(), so DNS pauses for
 * the swap. Peak upload RAM is one 4 KB fu_stream, independent of list size.
 */
int blocklist_store_upload_begin(uint32_t content_len,
                                 uint32_t expected_count,
                                 uint32_t *erase_bytes);
int blocklist_store_upload_write(const uint8_t *data, size_t len);
int blocklist_store_upload_finish(uint32_t *out_count);
void blocklist_store_upload_abort(void);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_BLOCKLIST_STORE_H */
