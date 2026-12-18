/* flash_upload.c - Pure C17 upload validation + streaming + erase planning. */
#include "flash_upload.h"

#include <string.h>

static uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t rd64le(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = (v << 8) | p[i];
    return v;
}

uint32_t flash_upload_erase_bytes(size_t len) {
    uint32_t l = (uint32_t)len;
    if (l == 0) return 0;
    return (l + FU_SECTOR - 1u) / FU_SECTOR * FU_SECTOR;
}

fu_result flash_upload_header(const uint8_t hdr[FU_HEADER_SIZE],
                              uint32_t content_len, uint32_t region_size,
                              fu_header *out) {
    if (out) {
        out->count = 0;
        out->version = 0;
        out->total_bytes = 0;
    }
    if (!hdr || !out) return FU_ERR_BAD_LENGTH;
    if (content_len < FU_HEADER_SIZE) return FU_ERR_TOO_SHORT;
    if (content_len > region_size) return FU_ERR_TOO_BIG;

    if (hdr[0] != 'E' || hdr[1] != 'S' || hdr[2] != 'P' || hdr[3] != 'H')
        return FU_ERR_BAD_MAGIC;

    uint32_t version = rd32le(hdr + 4);
    if (version != FU_VERSION) return FU_ERR_BAD_VERSION;

    uint32_t count = rd32le(hdr + 8);
    if (count == 0) return FU_ERR_ZERO_COUNT;

    uint64_t total = (uint64_t)FU_HEADER_SIZE + (uint64_t)count * FU_HASH_SIZE;
    if (total > (uint64_t)region_size) return FU_ERR_OVER_CAPACITY;
    if (total != (uint64_t)content_len) return FU_ERR_COUNT_MISMATCH;

    out->count = count;
    out->version = version;
    out->total_bytes = (uint32_t)total;
    return FU_OK;
}

fu_result flash_upload_plan(const uint8_t *img, size_t len, size_t part_size,
                            fu_plan *plan) {
    if (plan) {
        plan->count = 0;
        plan->version = 0;
        plan->erase_bytes = 0;
        plan->write_bytes = 0;
    }
    if (!img || !plan) return FU_ERR_BAD_LENGTH;
    if (len < FU_HEADER_SIZE) return FU_ERR_TOO_SHORT;

    fu_header h;
    fu_result r = flash_upload_header(img, (uint32_t)len, (uint32_t)part_size, &h);
    if (r != FU_OK) return r;

    /* Verify ascending order (binary search requires it). */
    uint64_t prev = 0;
    for (uint32_t i = 0; i < h.count; i++) {
        uint64_t v = rd64le(img + FU_HEADER_SIZE + (size_t)i * FU_HASH_SIZE);
        if (i > 0 && v < prev) return FU_ERR_NOT_SORTED;
        prev = v;
    }

    plan->count = h.count;
    plan->version = h.version;
    plan->write_bytes = (uint32_t)len;
    plan->erase_bytes = flash_upload_erase_bytes(len);
    return FU_OK;
}

void fu_stream_init(fu_stream *s, uint32_t total) {
    if (!s) return;
    s->total = total;
    s->written = 0;
    s->len = 0;
}

size_t fu_stream_append(fu_stream *s, const uint8_t *data, size_t n) {
    if (!s || !data || n == 0) return 0;
    if (s->written >= s->total) return 0;
    uint32_t left = s->total - s->written;
    if (s->len >= left) return 0;
    size_t space = sizeof(s->buf) - s->len;
    uint32_t remaining = left - (uint32_t)s->len;
    if (space > remaining) space = remaining;
    if (n > space) n = space;
    memcpy(s->buf + s->len, data, n);
    s->len += n;
    return n;
}

int fu_stream_ready(const fu_stream *s, int final) {
    if (!s || s->len == 0) return 0;
    if (s->len >= FU_STREAM_CHUNK) return 1;
    return final ? 1 : 0;
}

size_t fu_stream_write_len(const fu_stream *s, int final) {
    if (!s || s->len == 0) return 0;
    if (final) return s->len;
    return s->len & ~(size_t)3; /* keep flash offsets 4-byte aligned */
}

void fu_stream_commit(fu_stream *s, size_t n) {
    if (!s || n == 0 || n > s->len) return;
    s->written += (uint32_t)n;
    s->len -= n;
    if (s->len && n) memmove(s->buf, s->buf + n, s->len);
}

int fu_token_eq(const char *a, size_t alen, const char *b, size_t blen) {
    if (!a || !b) return 0;
    if (alen != blen) return 0;
    unsigned char diff = 0;
    for (size_t i = 0; i < alen; i++) diff |= (unsigned char)(a[i] ^ b[i]);
    return diff == 0;
}
