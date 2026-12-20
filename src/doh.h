/*
 * doh.h - M10b DNS-over-HTTPS upstream (device glue: mbedtls + lwIP).
 *
 * PSRAM boards (8 MB, e.g. XIAO ESP32-C5 / S3) get a persistent pool of 4
 * strict-TLS HTTPS connections (certificate + hostname verified against the
 * ESP CA bundle, never insecure) with session resumption and automatic
 * plain-DNS fallback on error / timeout / pool saturation. 4 MB no-PSRAM
 * boards keep DoH compiled but off (plain upstream only; enabling rejected).
 *
 * NVS cfg keys (namespace "cfg"):
 *   doh_enabled  bool (default 1 on PSRAM boards, 0 on no-PSRAM boards)
 *   doh_url      string (default https://cloudflare-dns.com/dns-query)
 *
 * Provisioning: DoH is idle (no upstream traffic on the setup AP) and is
 * armed on station connect (same gate as auto-update).
 */
#ifndef ESPHOLE_DOH_H
#define ESPHOLE_DOH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "doh_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DOH_WIRE_MAX 2048u            /* max DNS wire query/response bytes */
#define DOH_MIN_FREE_HEAP_BYTES 61440u /* keep > 60 KB free internal heap */
#define DOH_QUEUE_DEPTH 16u           /* queued jobs wait <= 250 ms */
#define DOH_COMP_DEPTH 8u             /* completion ring (worker -> main) */

/* Result of a config change (serial DOH_SET). */
typedef enum {
    DOH_SET_OK = 0,
    DOH_SET_BAD_URL = -1,
    DOH_SET_PSRAM_REQUIRED = -2,
    DOH_SET_NVS_FAIL = -3,
} doh_set_rc;

/* Snapshot for /stats, serial STATS/DOH_GET and the site console. */
typedef struct {
    bool supported;          /* PSRAM pool compiled/allocated */
    bool enabled;            /* cfg/doh_enabled */
    bool armed;              /* station connected / usable */
    bool healthy;            /* upstream health state machine */
    uint32_t conns;          /* established persistent TLS connections */
    uint32_t ok;             /* DoH responses delivered */
    uint32_t err;            /* DoH attempts that failed */
    uint32_t fallback;       /* queries served via plain fallback */
    uint32_t backoff_ms;     /* current health retry delay */
    char url[DOH_URL_MAX];
    char state[16];          /* unsupported|disabled|idle|healthy|backoff */
} doh_info;

/* Callback invoked from the main loop when a DoH job completes. `ok` true
 * means `resp` holds the verbatim DNS wire response (ID preserved). */
typedef void (*doh_done_cb)(uint32_t ref, const uint8_t *resp, size_t len,
                            bool ok);

typedef enum {
    DOH_SUBMIT_REJECTED = 0, /* pool unavailable/full: caller falls back */
    DOH_SUBMIT_RUNNING = 1,  /* dispatched to a TLS connection */
    DOH_SUBMIT_QUEUED = 2,   /* queued <=250 ms for a free connection */
} doh_submit_rc;

/* Initialise NVS config, PSRAM pool and 4 worker tasks (PSRAM boards only).
 * `arm_now` true when the station is already connected at boot; pass false in
 * provisioning mode and call doh_arm() once the station connects. */
void doh_init(bool arm_now);

/* Arm/disarm DoH use on station connect/disconnect or provisioning changes. */
void doh_arm(void);
void doh_disarm(void);

/* True when DoH is enabled, armed and the station is connected (callers use
 * this to decide between attempting DoH and normal plain forwarding). */
bool doh_pool_active(void);

/* Validate/save cfg/doh_enabled (+ optional cfg/doh_url). `url` NULL keeps the
 * current URL. Enabling on a board without PSRAM returns PSRAM_REQUIRED. */
doh_set_rc doh_set_config(bool enabled, const char *url);

/* Snapshot config/health/counters. */
void doh_get_info(doh_info *out);

/* Submit an original DNS wire query verbatim. On success completion at least
 * one callback (main loop) receives either the verbatim response or failure;
 * a rejected submission is handled synchronously by the caller as fallback. */
doh_submit_rc doh_submit(const uint8_t *req, size_t len, size_t max_resp,
                         doh_done_cb cb, uint32_t ref);

/* Main-loop pump: drains completions (invoking callbacks), expires queued jobs
 * after 250 ms and dispatches queued work to idle connections. Call every
 * DNS/TCP event loop iteration. */
void doh_poll(void);

/* Count one query served via plain fallback while DoH was enabled/armed. */
void doh_note_fallback(void);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_DOH_H */
