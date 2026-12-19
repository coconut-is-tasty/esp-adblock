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

/*
 * Shared M9b streaming installer used by /upload and the HTTPS pull path.
 *
 * `read_cb` returns >0 bytes read, 0 on EOF, or <0 on timeout/IO error.
 * The callback is first asked for exactly 16 header bytes; those are validated
 * with flash_upload_header() before any flash erase. `scratch` (>= 16 bytes,
 * normally 4 KB) is supplied by the caller so this module does not add another
 * permanent staging buffer. The body is streamed through fu_stream.
 *
 * On success returns 0 and fills out->count/erase_bytes. On failure returns a
 * BLI_ERR_* code, aborts/invalidate partial writes, and fills the relevant
 * detail fields (header_result/begin_result/finish_result) for callers that
 * need to preserve protocol-specific error messages.
 */
typedef int (*blocklist_stream_read_fn)(uint8_t *buf, size_t cap, void *ctx);

typedef enum {
    BLI_OK = 0,
    BLI_ERR_ARGS = -20,
    BLI_ERR_HEADER_EOF = -21,
    BLI_ERR_HEADER_TIMEOUT = -22,
    BLI_ERR_HEADER_INVALID = -23,
    BLI_ERR_BEGIN = -24,
    BLI_ERR_READ = -25,
    BLI_ERR_WRITE = -26,
    BLI_ERR_FINISH = -27,
} bli_result;

typedef struct {
    uint32_t count;
    uint32_t erase_bytes;
    int header_result;   /* fu_result when BLI_ERR_HEADER_INVALID */
    int begin_result;    /* blocklist_store_upload_begin() detail */
    int finish_result;   /* blocklist_store_upload_finish() detail */
} blocklist_install_result;

int blocklist_install_stream(blocklist_stream_read_fn read_cb, void *ctx,
                             uint32_t content_len, uint8_t *scratch,
                             size_t scratch_cap, blocklist_install_result *out);

/* Erase the header sector so a partial/unverified table can never serve after
 * a reboot; falls back to the embedded list. Safe to call when idle. */
void blocklist_store_invalidate(void);

/* SHA-256 (lowercase 64 hex) of the currently mapped ESPH image. Returns 0 on
 * success, -1 if no valid partition table is mapped. */
int blocklist_store_hash_installed(char out_sha[65]);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_BLOCKLIST_STORE_H */
