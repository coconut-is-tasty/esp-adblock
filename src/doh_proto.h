/*
 * doh_proto.h - Pure C17 DNS-over-HTTPS protocol helpers (host-testable).
 *
 * No Arduino / mbedtls includes. Covers:
 *   - strict https:// URL validation/parsing (host, port, path) for DoH
 *   - HTTP/1.1 POST header builder (application/dns-message, keep-alive)
 *   - incremental HTTP response parser (Content-Length + chunked + close)
 *   - wire-format response validation (verbatim bytes, query ID preserved)
 *   - upstream health/backoff state machine (30 s .. 15 min)
 *   - pool admission policy (4 conns, queue <=250 ms then fallback)
 */
#ifndef ESPHOLE_DOH_PROTO_H
#define ESPHOLE_DOH_PROTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DOH_URL_MAX 192
#define DOH_HOST_MAX 128
#define DOH_PATH_MAX 128
#define DOH_POOL_SIZE 4u
#define DOH_QUEUE_WAIT_MS 250u
#define DOH_BACKOFF_MIN_MS 30000u
#define DOH_BACKOFF_MAX_MS 900000u /* 15 min */
#define DOH_URL_DEFAULT "https://cloudflare-dns.com/dns-query"

typedef struct {
    char host[DOH_HOST_MAX]; /* lowercased hostname (no brackets/port) */
    uint16_t port;           /* 1..65535 (default 443) */
    char path[DOH_PATH_MAX]; /* starts with '/' */
} doh_url;

/*
 * Parse/validate a strict https://host[:port][/path] URL. Host is lowercased.
 * Returns true on success and fills *out. Rejects non-https schemes, userinfo,
 * whitespace/control characters, invalid labels/ports and overlong fields.
 */
bool doh_url_parse(const char *url, doh_url *out);

/* Format the parsed URL back into canonical https://host[:port]/path form.
 * Returns bytes written or 0 on overflow/invalid input. */
size_t doh_url_format(const doh_url *u, char *out, size_t cap);

/*
 * Build the HTTP/1.1 POST request headers (terminated by \r\n\r\n) for a
 * body of body_len DNS wire bytes. The caller sends `out` followed by the
 * original query wire bytes unchanged. Returns header length or -1 on
 * invalid input/overflow.
 */
int doh_http_build_headers(const doh_url *u, size_t body_len, char *out,
                           size_t cap);

/* ---- HTTP response parsing ---- */

typedef enum {
    DOH_HTTP_OK = 1,
    DOH_HTTP_INCOMPLETE = 0,
    DOH_HTTP_ERR_STATUS = -1,
    DOH_HTTP_ERR_HEADERS = -2,
    DOH_HTTP_ERR_LENGTH = -3,
    DOH_HTTP_ERR_CHUNKED = -4,
    DOH_HTTP_ERR_DNS = -5,
    DOH_HTTP_ERR_ID = -6,
    DOH_HTTP_ERR_TOO_BIG = -7,
} doh_http_rc;

typedef struct {
    int status;              /* HTTP status code (200 on success) */
    bool chunked;
    bool has_content_length;
    size_t content_length;
    bool connection_close;   /* response asked to close the connection */
} doh_http_info;

/*
 * Parse an HTTP response buffer. `req_wire`/`req_len` is the original DNS
 * query; the response body must be at least 12 bytes with the same 16-bit ID
 * and QR=1. Body bytes are copied verbatim into `out` (never rewritten).
 * Returns DOH_HTTP_OK when a complete response body is available,
 * DOH_HTTP_INCOMPLETE when more bytes are needed, or a negative error code.
 * `info` may be NULL; on DOH_HTTP_INCOMPLETE with complete headers status/
 * flags are filled if available.
 */
doh_http_rc doh_http_parse_response(const uint8_t *raw, size_t raw_len,
                                    const uint8_t *req_wire, size_t req_len,
                                    uint8_t *out, size_t out_cap,
                                    size_t *out_len, doh_http_info *info);

/*
 * Validate a raw DNS wire response against the original query. Does not
 * modify any bytes. Returns true when len >= 12, ID matches, and QR=1.
 */
bool doh_wire_response_valid(const uint8_t *req, size_t req_len,
                             const uint8_t *resp, size_t resp_len);

/* ---- Health / backoff state machine ---- */

typedef struct {
    bool healthy;          /* true while upstream is usable */
    uint32_t backoff_ms;   /* current delay before next probe (30s..15min) */
    uint32_t next_probe_ms;/* millis() timestamp when probe allowed */
    uint32_t fails;        /* consecutive failures */
} doh_health;

void doh_health_init(doh_health *h);
bool doh_health_can_attempt(const doh_health *h, uint32_t now_ms);
void doh_health_mark_ok(doh_health *h);
void doh_health_mark_fail(doh_health *h, uint32_t now_ms);
const char *doh_health_state(const doh_health *h); /* "healthy"/"backoff" */

/* ---- Pool admission policy ---- */

typedef enum {
    DOH_ADMIT_RUN = 1,      /* a pool slot is free: dispatch now */
    DOH_ADMIT_QUEUE = 2,    /* pool full: queue up to DOH_QUEUE_WAIT_MS */
    DOH_ADMIT_FALLBACK = 3, /* queue full or wait elapsed: use plain DNS */
} doh_admit_rc;

/*
 * Decide whether an in-flight query can run, wait in the queue, or must fall
 * back to plain DNS. `busy` is the number of in-flight pool slots, `waited_ms`
 * how long this query has already waited (0 on first submit).
 */
doh_admit_rc doh_pool_admit(unsigned busy, unsigned pool_size,
                            uint32_t waited_ms, bool queue_room);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_DOH_PROTO_H */
