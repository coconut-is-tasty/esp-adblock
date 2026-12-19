/*
 * update_verify.h - Pure C17 helpers for the M9b HTTPS auto-update path.
 * No Arduino / esp_* includes (host-testable).
 *
 *   - SHA-256 (incremental + hex helpers)
 *   - list-manifest.json parsing / comparison
 *   - downloaded-artifact size + SHA verification
 *   - must-resolve self-test callback driver
 *   - prev-artifact rollback selection
 */
#ifndef ESPHOLE_UPDATE_VERIFY_H
#define ESPHOLE_UPDATE_VERIFY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AU_SHA256_HEX_LEN 64
#define AU_SHA256_HEX_CAP 65
#define AU_TIER_MAX 16
#define AU_PUBLISHED_MAX 32
#define AU_RESULT_MAX 16

/* ---- SHA-256 ---- */
typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t data[64];
    size_t datalen;
} au_sha256_ctx;

void au_sha256_init(au_sha256_ctx *ctx);
void au_sha256_update(au_sha256_ctx *ctx, const void *data, size_t len);
void au_sha256_final(au_sha256_ctx *ctx, uint8_t out[32]);

/* Lowercase 64-hex digest (out must hold AU_SHA256_HEX_CAP bytes). */
void au_sha256_hex(const uint8_t digest[32], char out[AU_SHA256_HEX_CAP]);

/* 1 if `s` is exactly 64 hex characters, else 0. */
int au_sha256_is_hex(const char *s);

/* Case-insensitive comparison of two 64-hex strings. 0 if equal. */
int au_sha256_hex_eq(const char *a, const char *b);

/* Parse 64 hex chars into 32 bytes. Returns 0 on success, -1 on bad input. */
int au_sha256_parse_hex(const char *hex, uint8_t out[32]);

/* ---- list-manifest.json (top-level fields only) ---- */
typedef struct {
    int valid;
    char tier[AU_TIER_MAX];
    uint32_t count;
    uint32_t bytes;
    char sha256[AU_SHA256_HEX_CAP];
    char published_at[AU_PUBLISHED_MAX];
    int has_prev;
    char prev_sha256[AU_SHA256_HEX_CAP];
} au_manifest;

/*
 * Parse the published list-manifest.json. Only top-level fields are used;
 * nested `sources[].sha256` values are skipped. Requires tier, count, bytes,
 * sha256; bytes must equal 16 + count*8. `prev_sha256` may be null/absent.
 * Returns 0 on success (out->valid == 1), -1 on malformed/incomplete input.
 */
int au_parse_list_manifest(const char *json, size_t len, au_manifest *out);

/* Update decision. */
typedef enum {
    AU_DECISION_INSTALL = 0,      /* installed SHA differs / unknown */
    AU_DECISION_UP_TO_DATE = 1,   /* installed SHA matches manifest */
    AU_DECISION_BAD_MANIFEST = -1,
} au_update_decision;

au_update_decision au_decide_update(const au_manifest *m,
                                    const char *installed_sha);

/* Artifact verification. `expected_bytes == 0` means "size unknown". */
typedef enum {
    AU_VERIFY_OK = 0,
    AU_VERIFY_SIZE = -1,
    AU_VERIFY_SHA = -2,
    AU_VERIFY_BAD_ARG = -3,
} au_verify_result;

au_verify_result au_verify_artifact(uint32_t expected_bytes,
                                    const char *expected_sha,
                                    uint32_t got_bytes,
                                    const char *got_sha);

/* ---- must-resolve self-test ---- */
/* Callback returns 1 if the name is blocked (or a parent suffix is blocked). */
typedef int (*au_lookup_fn)(const char *name, void *ctx);

/*
 * Run every must-resolve name through `lookup`. Returns 0 if all resolve
 * (no hits), 1 if any hit (and stores its index in *out_hit when non-NULL),
 * or -1 on bad arguments.
 */
int au_self_test(const char *const *names, size_t count, au_lookup_fn lookup,
                 void *ctx, size_t *out_hit);

/* ---- rollback selection ---- */
typedef enum {
    AU_ROLLBACK_NONE = 0,     /* manifest has no usable prev_sha256 */
    AU_ROLLBACK_AVAILABLE = 1,/* install prev_sha256 */
    AU_ROLLBACK_ALREADY = 2,  /* installed_sha already equals prev_sha256 */
} au_rollback_status;

/*
 * Select the published prev artifact. `installed_sha` may be NULL to force
 * selection after a just-installed candidate (auto self-test rollback).
 * Copies the 64-hex target into out_sha when available.
 */
au_rollback_status au_rollback_select(const au_manifest *m,
                                      const char *installed_sha,
                                      char out_sha[AU_SHA256_HEX_CAP]);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_UPDATE_VERIFY_H */
