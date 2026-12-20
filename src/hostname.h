/*
 * hostname.h - mDNS hostname validation + NVS-agnostic persistence (pure C).
 *
 * The board advertises itself as <hostname>.local. The label is stored in NVS
 * cfg/hostname (device side, mdns_adv.cpp) and can be changed at runtime with
 * the HOSTNAME_SET serial verb. Keeping validation + the store round-trip here
 * makes both host-testable.
 */
#ifndef ESPHOLE_HOSTNAME_H
#define ESPHOLE_HOSTNAME_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HOSTNAME_MAX 32
#define HOSTNAME_DEFAULT "esp-adblock"

/* 1 if `s` is a valid hostname label: 1..32 chars from [A-Za-z0-9-], no dots
 * (the ".local" suffix is added by mDNS), must not begin or end with '-'. */
int hostname_valid(const char *s);

/* Canonicalize (lowercase) and validate `in` into `out` (NUL-terminated).
 * Returns the label length (1..32) on success, 0 on invalid input/overflow. */
size_t hostname_normalize(const char *in, char *out, size_t cap);

/* Persistence backend (NVS on device, in-memory in host tests).
 *   load: copy the stored label into out (NUL-terminated); return 1 if a value
 *         is present, 0 if absent.
 *   save: persist value; return 1 on success, 0 on failure. */
typedef struct {
    int (*load)(char *out, size_t cap, void *ctx);
    int (*save)(const char *value, void *ctx);
    void *ctx;
} hostname_store;

/* Install the active persistence backend (ctx is passed through). */
void hostname_set_store(const hostname_store *st);

/* Load the active hostname: stored label if valid, else HOSTNAME_DEFAULT. */
void hostname_store_get(char *out, size_t cap);

/* Validate + normalize + persist. Returns 1 saved, 0 invalid label,
 * -1 storage failure / no store installed. */
int hostname_store_set(const char *label, char *norm, size_t normcap);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_HOSTNAME_H */
