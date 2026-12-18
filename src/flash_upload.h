/*
 * flash_upload.h - Pure C17 helpers for the blocklist upload path.
 * No Arduino / esp_* includes (host-testable).
 *
 * The device glue (blocklist_store.cpp) uses these to:
 *   - validate the first 16 bytes of an upload *before* touching flash
 *   - stream the body through a 4 KB staging buffer (independent of list size)
 *   - compute the exact erase sector plan (4 KB sectors)
 */
#ifndef ESPHOLE_FLASH_UPLOAD_H
#define ESPHOLE_FLASH_UPLOAD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FU_SECTOR       4096u                       /* flash erase sector */
#define FU_HEADER_SIZE  16u
#define FU_HASH_SIZE    8u
#define FU_VERSION      1u
#define FU_STREAM_CHUNK 4096u                       /* upload staging buffer */

typedef enum {
    FU_OK = 0,
    FU_ERR_TOO_SHORT = -1,       /* smaller than one header */
    FU_ERR_TOO_BIG = -2,         /* larger than the partition */
    FU_ERR_BAD_MAGIC = -3,       /* not "ESPH" */
    FU_ERR_BAD_LENGTH = -4,      /* generic format error (kept for callers) */
    FU_ERR_NOT_SORTED = -5,      /* hashes not ascending (would break binary search) */
    FU_ERR_BAD_VERSION = -6,     /* version != FU_VERSION */
    FU_ERR_ZERO_COUNT = -7,      /* count == 0 */
    FU_ERR_COUNT_MISMATCH = -8,  /* 16 + count*8 != Content-Length */
    FU_ERR_OVER_CAPACITY = -9,   /* 16 + count*8 > blocks region */
} fu_result;

typedef struct {
    uint32_t count;
    uint32_t version;
    uint32_t total_bytes;        /* 16 + count*8 */
} fu_header;

/*
 * Validate the first 16 bytes of an upload against the declared Content-Length
 * and this board's "blocks" region size. Checks magic, version == 1, count > 0,
 * exact length (16 + count*8 == content_len) and capacity. Never touches flash.
 * On FU_OK fills *out.
 */
fu_result flash_upload_header(const uint8_t hdr[FU_HEADER_SIZE],
                              uint32_t content_len, uint32_t region_size,
                              fu_header *out);

typedef struct {
    uint32_t count;
    uint32_t version;
    uint32_t erase_bytes;        /* size of region to erase (sector-aligned, >= len) */
    uint32_t write_bytes;        /* bytes actually written (== len) */
} fu_plan;

/*
 * Validate a complete in-RAM blocklist image of `len` bytes destined for a
 * partition of `part_size` bytes. Used by host tests and any full-image
 * validation path; the live /upload path uses flash_upload_header() plus
 * fu_stream instead so it never allocates the body.
 */
fu_result flash_upload_plan(const uint8_t *img, size_t len, size_t part_size,
                            fu_plan *plan);

/* Sector-aligned round-up of `len`. */
uint32_t flash_upload_erase_bytes(size_t len);

/*
 * Header-first streaming staging buffer.
 *
 * The caller appends arbitrary network chunks. `buf` accumulates them and is
 * written to flash only when it is full (4 KB) or when the caller declares the
 * final chunk. This keeps the flash write offset and source 4-byte aligned and
 * makes peak RAM independent of the blocklist size.
 *
 * Invariants:
 *   written + len <= total
 *   total is 16 + count*8 (always a multiple of 8), so the final write is
 *   4-byte aligned in practice.
 */
typedef struct {
    uint32_t total;              /* total bytes to write (Content-Length) */
    uint32_t written;            /* bytes already written to flash */
    size_t len;                  /* bytes currently buffered */
    uint8_t buf[FU_STREAM_CHUNK];/* 4-byte aligned: follows 32-bit members */
} fu_stream;

void fu_stream_init(fu_stream *s, uint32_t total);

/* Append up to `n` bytes; returns the number accepted (0 when full/complete). */
size_t fu_stream_append(fu_stream *s, const uint8_t *data, size_t n);

/* True when the buffer should be flushed: full, or `final` and non-empty. */
int fu_stream_ready(const fu_stream *s, int final);

/* Bytes to write from s->buf now. Mid-stream writes are rounded down to 4. */
size_t fu_stream_write_len(const fu_stream *s, int final);

/* Mark `n` bytes from the front as written; moves any leftover to the front. */
void fu_stream_commit(fu_stream *s, size_t n);

/* Constant-time-ish string equality used by the token check (dual, pure C). */
int fu_token_eq(const char *a, size_t alen, const char *b, size_t blen);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_FLASH_UPLOAD_H */
