/* blocklist_store.c - Device glue: mmap the "blocks" partition, serialized lookup. */
#include "blocklist_store.h"
#include "blocklist_lookup.h"
#include "board_config.h"
#include "flash_upload.h"
#include "update_verify.h"

#include <Arduino.h>
#include <esp_partition.h>
#include <esp_task_wdt.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <string.h>

static const esp_partition_t *s_part = NULL;
static esp_partition_mmap_handle_t s_mmap_handle = 0;
static const uint8_t *s_mmap_base = NULL;
static const uint64_t *s_table = NULL;
static uint32_t s_count = 0;

/* Emulated (RAM) fallback list used before the partition is populated. */
static const uint64_t *s_emu_table = NULL;
static size_t s_emu_count = 0;

static SemaphoreHandle_t s_lock = NULL;

/* Streaming upload state (M8c): one 4 KB staging buffer, independent of list
 * size. The lookup mutex is held from begin() to finish()/abort(). */
static fu_stream s_up;
static bool s_up_active = false;
static uint32_t s_up_expected = 0;
static uint32_t s_up_content_len = 0;
static const uint32_t kEraseChunk = 16u * FU_SECTOR; /* 64 KB per WDT feed */

static void ensure_lock(void) {
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
}

/* Take s_lock, feeding the task watchdog while waiting. During an M9b HTTPS
 * install the update task holds this mutex across download + flash writes, so
 * DNS/HTTP callers on the loop task may wait many seconds for the swap. A
 * blocking portMAX_DELAY take would stop the loop task from feeding TWDT and
 * trip the 30 s watchdog; wait in 100 ms slices instead. */
static void lock_take(void) {
    if (!s_lock) return;
    if (xSemaphoreTake(s_lock, 0) == pdTRUE) return;
    bool wdt_user = (esp_task_wdt_status(NULL) == ESP_OK);
    while (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) {
        if (wdt_user) esp_task_wdt_reset();
    }
}

/* Caller MUST hold s_lock. Drops the mapping and lookup pointers. */
static void unmap_locked(void) {
    if (s_mmap_base) {
        esp_partition_munmap(s_mmap_handle);
        s_mmap_base = NULL;
        s_mmap_handle = 0;
    }
    s_table = NULL;
    s_count = 0;
}

/* Remap the partition from scratch (caller MUST hold s_lock). */
static int remap_locked(void) {
    unmap_locked();
    if (!s_part) return -1;
    const void *ptr = NULL;
    esp_err_t err = esp_partition_mmap(s_part, 0, s_part->size,
                                       ESP_PARTITION_MMAP_DATA, &ptr, &s_mmap_handle);
    if (err != ESP_OK || !ptr) {
        s_mmap_base = NULL;
        s_table = NULL;
        s_count = 0;
        s_mmap_handle = 0;
        return -1;
    }
    s_mmap_base = (const uint8_t *)ptr;
    bl_info info;
    uint32_t count = blocklist_validate(s_mmap_base, s_part->size, &info);
    if (count == 0) {
        unmap_locked();
        return -1;
    }
    s_table = (const uint64_t *)(s_mmap_base + BL_HEADER_SIZE);
    s_count = count;
    return 0;
}

int blocklist_store_init(void) {
    ensure_lock();

    /* Find by LABEL, not subtype. */
    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                      ESP_PARTITION_SUBTYPE_ANY, "blocks");
    if (!s_part) {
        Serial.println("[blocklist] 'blocks' partition NOT FOUND");
        return 0;
    }

    if (remap_locked() != 0) {
        Serial.println("[blocklist] partition mapped but header invalid/empty; using fallback");
        /* Leave s_table NULL, s_count 0 -> callers fall back. */
        return 0;
    }

    bl_info info;
    blocklist_validate(s_mmap_base, s_part->size, &info);
    Serial.printf("[blocklist] mapped %u hashes (version %u) from 'blocks' @ %p\n",
                  (unsigned)s_count, (unsigned)info.version, (void *)s_mmap_base);
    return 1;
}

uint32_t blocklist_store_count(void) {
    return s_count ? s_count : (uint32_t)s_emu_count;
}

uint32_t blocklist_store_capacity(void) {
    if (s_part) return s_part->size;
    return board_blocks_bytes();
}

void blocklist_store_set_emulated(const uint64_t *sorted_hashes, size_t count) {
    s_emu_table = sorted_hashes;
    s_emu_count = count;
}

int blocklist_store_lookup_suffix(const char *norm_name) {
    if (!norm_name) return 0;
    ensure_lock();
    int hit = 0;
    lock_take();

    if (s_table && s_count) {
        hit = blocklist_lookup_suffix(s_table, s_count, norm_name);
    } else if (s_emu_table && s_emu_count) {
        hit = blocklist_lookup_suffix(s_emu_table, s_emu_count, norm_name);
    }

    if (s_lock) xSemaphoreGive(s_lock);
    return hit;
}

/* Flush full 4 KB chunks (or the final tail) from s_up.buf to flash. Caller
 * MUST hold s_lock. */
static int up_flush_locked(int final) {
    while (fu_stream_ready(&s_up, final)) {
        size_t n = fu_stream_write_len(&s_up, final);
        if (n == 0) break;
        esp_err_t err = esp_partition_write(s_part, s_up.written, s_up.buf, n);
        if (err != ESP_OK) {
            Serial.printf("[blocklist] stream write failed @%u: %d\n",
                          (unsigned)s_up.written, (int)err);
            return -1;
        }
        fu_stream_commit(&s_up, n);
        esp_task_wdt_reset();
        yield();
        if (!final) break; /* one 4 KB chunk per call */
    }
    return 0;
}

int blocklist_store_upload_begin(uint32_t content_len, uint32_t expected_count,
                                 uint32_t *erase_bytes) {
    ensure_lock();
    if (!s_part) return -3;
    if (s_up_active) return -4;
    if (content_len < FU_HEADER_SIZE || content_len > s_part->size) return -1;
    uint64_t total = (uint64_t)FU_HEADER_SIZE + (uint64_t)expected_count * FU_HASH_SIZE;
    if (expected_count == 0 || total != content_len) return -2;

    uint32_t erase = flash_upload_erase_bytes(content_len);
    if (erase == 0 || erase > s_part->size) return -1;

    lock_take();

    /* 1) Unmap so no lookup can see a half-written region. */
    unmap_locked();

    /* 2) Erase only ceil(content_len / 4096) sectors, in watchdog-safe chunks. */
    esp_err_t err = ESP_OK;
    for (uint32_t off = 0; off < erase; off += kEraseChunk) {
        uint32_t n = erase - off;
        if (n > kEraseChunk) n = kEraseChunk;
        err = esp_partition_erase_range(s_part, off, n);
        if (err != ESP_OK) break;
        esp_task_wdt_reset();
        yield();
    }
    if (err != ESP_OK) {
        Serial.printf("[blocklist] upload erase failed @%u: %d\n", (unsigned)erase, (int)err);
        remap_locked();
        if (s_lock) xSemaphoreGive(s_lock);
        return -5;
    }

    fu_stream_init(&s_up, content_len);
    s_up_expected = expected_count;
    s_up_content_len = content_len;
    s_up_active = true;
    if (erase_bytes) *erase_bytes = erase;
    Serial.printf("[blocklist] upload begin: %u B, erase %u B (%u sectors), expect %u hashes\n",
                  (unsigned)content_len, (unsigned)erase,
                  (unsigned)(erase / FU_SECTOR), (unsigned)expected_count);
    return 0;
}

int blocklist_store_upload_write(const uint8_t *data, size_t len) {
    if (!s_up_active || !s_part) return -1;
    if (!data && len) return -1;
    size_t off = 0;
    while (off < len) {
        size_t n = fu_stream_append(&s_up, data + off, len - off);
        if (n == 0) return -2; /* more bytes than Content-Length */
        off += n;
        if (fu_stream_ready(&s_up, 0)) {
            if (up_flush_locked(0) != 0) return -6;
        }
    }
    return 0;
}

int blocklist_store_upload_finish(uint32_t *out_count) {
    if (!s_up_active || !s_part) return -1;

    if (up_flush_locked(1) != 0) {
        blocklist_store_upload_abort();
        return -6;
    }
    if (s_up.written != s_up_content_len) {
        blocklist_store_upload_abort();
        return -7;
    }

    uint32_t expected = s_up_expected;
    int rr = remap_locked();
    if (rr != 0 || s_count != expected) {
        Serial.printf("[blocklist] post-write validation failed: got %u expected %u\n",
                      (unsigned)s_count, (unsigned)expected);
        /* Invalidate the header so a partial table can never serve after a
         * reboot. The old list was already erased at begin. */
        unmap_locked();
        esp_err_t ierr = esp_partition_erase_range(s_part, 0, FU_SECTOR);
        esp_task_wdt_reset();
        /* Only re-map when the header really was destroyed; otherwise stay on
         * the embedded fallback rather than ever serving a partial table. */
        if (ierr == ESP_OK) remap_locked();
        if (s_lock) xSemaphoreGive(s_lock);
        s_up_active = false;
        return -8;
    }

    uint32_t written = s_up.written;
    if (s_lock) xSemaphoreGive(s_lock);
    s_up_active = false;
    if (out_count) *out_count = s_count;
    Serial.printf("[blocklist] streamed upload OK: %u hashes (%u bytes)\n",
                  (unsigned)s_count, (unsigned)written);
    return 0;
}

void blocklist_store_upload_abort(void) {
    if (!s_up_active || !s_part) return;
    Serial.println("[blocklist] upload aborted; invalidating partial table");
    unmap_locked();
    bool header_dead = (s_up.written == 0); /* begin erased the whole range */
    if (s_up.written > 0) {
        esp_err_t err = esp_partition_erase_range(s_part, 0, FU_SECTOR);
        if (err != ESP_OK) {
            Serial.printf("[blocklist] invalidate erase failed: %d\n", (int)err);
        } else {
            header_dead = true;
        }
        esp_task_wdt_reset();
    }
    /* Re-map only after the header is known dead: never leave a half-written
     * table serving. Staying unmapped falls back to the embedded list. */
    if (header_dead) remap_locked();
    if (s_lock) xSemaphoreGive(s_lock);
    s_up_active = false;
}

/* Shared M9b streaming installer: header-first validation before any erase,
 * then body bytes through the existing 4 KB fu_stream staging buffer. Used by
 * both /upload and the HTTPS pull path. */
int blocklist_install_stream(blocklist_stream_read_fn read_cb, void *ctx,
                             uint32_t content_len, uint8_t *scratch,
                             size_t scratch_cap, blocklist_install_result *out) {
    blocklist_install_result local;
    memset(&local, 0, sizeof(local));
    if (out) *out = local;
    if (!read_cb || !scratch || scratch_cap < FU_HEADER_SIZE)
        return BLI_ERR_ARGS;

    /* 1) Read ONLY the 16-byte header. No flash access before validation. */
    size_t got = 0;
    while (got < FU_HEADER_SIZE) {
        size_t want = FU_HEADER_SIZE - got;
        int n = read_cb(scratch + got, want, ctx);
        if (n < 0) {
            if (out) *out = local;
            return BLI_ERR_HEADER_TIMEOUT;
        }
        if (n == 0) {
            if (out) *out = local;
            return BLI_ERR_HEADER_EOF;
        }
        if ((size_t)n > want) {
            if (out) *out = local;
            return BLI_ERR_HEADER_TIMEOUT;
        }
        got += (size_t)n;
    }

    fu_header fh;
    fu_result vr = flash_upload_header(scratch, content_len,
                                       blocklist_store_capacity(), &fh);
    if (vr != FU_OK) {
        local.header_result = (int)vr;
        if (out) *out = local;
        return BLI_ERR_HEADER_INVALID;
    }

    /* 2) Mutex + munmap + erase only the needed sectors. */
    uint32_t erase_bytes = 0;
    int r = blocklist_store_upload_begin(content_len, fh.count, &erase_bytes);
    if (r != 0) {
        local.begin_result = r;
        if (out) *out = local;
        return BLI_ERR_BEGIN;
    }
    local.erase_bytes = erase_bytes;

    /* 3) Write the already-read header, then stream the remaining body. */
    r = blocklist_store_upload_write(scratch, FU_HEADER_SIZE);
    if (r != 0) {
        blocklist_store_upload_abort();
        if (out) *out = local;
        return BLI_ERR_WRITE;
    }

    uint32_t remaining = content_len - FU_HEADER_SIZE;
    while (remaining > 0) {
        size_t want = (remaining < scratch_cap) ? (size_t)remaining : scratch_cap;
        int n = read_cb(scratch, want, ctx);
        if (n <= 0 || (size_t)n > want) {
            blocklist_store_upload_abort();
            if (out) *out = local;
            return BLI_ERR_READ;
        }
        r = blocklist_store_upload_write(scratch, (size_t)n);
        if (r != 0) {
            blocklist_store_upload_abort();
            if (out) *out = local;
            return BLI_ERR_WRITE;
        }
        remaining -= (uint32_t)n;
    }

    /* 4) Flush tail, re-mmap, assert count, release mutex. */
    uint32_t count = 0;
    r = blocklist_store_upload_finish(&count);
    if (r != 0) {
        local.finish_result = r;
        if (out) *out = local;
        return BLI_ERR_FINISH;
    }
    local.count = count;
    if (out) *out = local;
    return BLI_OK;
}

void blocklist_store_invalidate(void) {
    ensure_lock();
    lock_take();
    if (s_up_active) {
        if (s_lock) xSemaphoreGive(s_lock);
        return; /* never invalidate underneath an active streamed install */
    }
    if (s_part) {
        unmap_locked();
        esp_err_t err = esp_partition_erase_range(s_part, 0, FU_SECTOR);
        esp_task_wdt_reset();
        if (err == ESP_OK) {
            /* Header is destroyed: remap fails validation and falls back. */
            (void)remap_locked();
        } else {
            Serial.printf("[blocklist] invalidate header erase failed: %d\n",
                          (int)err);
            /* Stay unmapped rather than serve an unverified partition. */
        }
    }
    if (s_lock) xSemaphoreGive(s_lock);
}

int blocklist_store_hash_installed(char out_sha[65]) {
    if (!out_sha) return -1;
    out_sha[0] = '\0';
    ensure_lock();
    lock_take();
    int rc = -1;
    if (s_mmap_base && s_table && s_count > 0) {
        uint32_t bytes = BL_HEADER_SIZE + s_count * 8u;
        au_sha256_ctx ctx;
        au_sha256_init(&ctx);
        au_sha256_update(&ctx, s_mmap_base, bytes);
        uint8_t digest[32];
        au_sha256_final(&ctx, digest);
        au_sha256_hex(digest, out_sha);
        rc = 0;
    }
    if (s_lock) xSemaphoreGive(s_lock);
    return rc;
}
