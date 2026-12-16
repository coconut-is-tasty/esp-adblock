/*
 * upload_token.h - Per-device upload token stored in NVS (glue layer).
 *
 * NVS namespace "cfg", key "token". On first boot (token absent) a random
 * 16-hex-char token is generated, saved, and printed ONCE to the boot log.
 * /upload authenticates against this NVS token; the compile-time default
 * (ESPHOLE_UPLOAD_TOKEN) is only a last-resort fallback if NVS is empty.
 */
#ifndef ESPHOLE_UPLOAD_TOKEN_H
#define ESPHOLE_UPLOAD_TOKEN_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UPLOAD_TOKEN_MAX 64 /* max length from the protocol */
#define UPLOAD_TOKEN_MIN 8

/* Ensure a token exists in NVS (generate+save one on first boot). Returns the
 * active token in `out` (NUL-terminated) and true on success. Prints the token
 * once on generation. */
bool upload_token_init(char *out, size_t outcap);

/* Copy the current NVS token into `out` (no generation). Returns true if set. */
bool upload_token_get(char *out, size_t outcap);

/* Validate + save a new token (length 8..64). Returns true on success. */
bool upload_token_set(const char *tok);

/* Compare a candidate token against the active NVS token (or fallback). */
bool upload_token_matches(const char *candidate, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_UPLOAD_TOKEN_H */
