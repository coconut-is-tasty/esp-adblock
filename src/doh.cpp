/*
 * doh.cpp - M10b DNS-over-HTTPS upstream pool (mbedtls + lwIP, PSRAM boards).
 *
 * Four persistent TLS connections (one in-flight query per connection, no
 * pipelining). Queries are forwarded verbatim (application/dns-message POST)
 * and responses returned verbatim with the client's DNS ID untouched. All
 * TLS allocations, worker stacks, jobs and buffers live in PSRAM on 8 MB
 * boards; internal heap is guarded (>60 KB free) before work/connections.
 *
 * Strict TLS: MBEDTLS_SSL_VERIFY_REQUIRED + esp_crt_bundle_attach() +
 * mbedtls_ssl_set_hostname() (SNI + certificate hostname check). Session
 * tickets are enabled and the session is saved/restored across reconnects.
 *
 * Health: handshake/TLS/HTTP/timeout failures mark the upstream unhealthy,
 * close the connection and fall back to plain DNS with exponential backoff
 * (30 s .. 15 min). A single probe is admitted when backoff expires; the
 * first success recovers the pool. Pool saturation queues jobs for at most
 * 250 ms before falling back; queue expiry itself does not poison health.
 */
#include "doh.h"

#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <esp_memory_utils.h>
#include <esp_crt_bundle.h>

/* Arduino's IPAddress.h declares INADDR_NONE/ANY; lwIP #defines them too. */
#undef INADDR_NONE
#undef INADDR_ANY
#undef INADDR_BROADCAST
#undef INADDR_LOOPBACK
#include <lwip/sockets.h>
#include <lwip/inet.h>
#include <lwip/netdb.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>
#include <freertos/idf_additions.h>

#include <mbedtls/platform.h>
#include <mbedtls/ssl.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/net_sockets.h>

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define DOH_NVS_NS "cfg"
#define DOH_NVS_ENABLED "doh_enabled"
#define DOH_NVS_URL "doh_url"

#define DOH_WORKER_STACK 12288u
#define DOH_WORKER_PRIO 1u
#define DOH_CONNECT_TIMEOUT_MS 2500u
#define DOH_TLS_TIMEOUT_MS 3000u
#define DOH_SEND_TIMEOUT_MS 3000u
#define DOH_RESPONSE_TIMEOUT_MS 4000u
#define DOH_HTTP_RAW_MAX (DOH_WIRE_MAX + 3072u)

typedef enum {
    CS_IDLE = 0,
    CS_BUSY = 1,
    CS_DONE = 2,
    CS_DEAD = 3,
} conn_state;

typedef struct {
    uint32_t ref;
    doh_done_cb cb;
    uint16_t req_len;
    uint16_t max_resp;
    bool probe;
    uint32_t expire_ms; /* queue deadline (millis) */
    uint8_t req[DOH_WIRE_MAX];
} doh_job;

typedef struct {
    int conn_index;
    uint32_t ref;
    doh_done_cb cb;
    bool ok;
    bool probe;
    bool mark_health;     /* worker failure: may change health */
    bool from_worker;
    uint32_t latency_ms;
    const char *reason;
    uint16_t len;
    uint8_t resp[DOH_WIRE_MAX];
} doh_comp;

typedef struct {
    int fd;
    uint32_t deadline_ms;
} doh_tls_io;

typedef struct {
    int index;
    TaskHandle_t task;
    conn_state state; /* protected by s_mu */
    doh_job job;      /* inbox (protected by s_mu) */

    /* Worker-private fields. */
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_ssl_session session;
    bool mbed_inited;
    bool ssl_inited;
    bool session_valid;
    bool tls_up;
    int fd;
    doh_tls_io bio;
    uint32_t url_gen;
    char host_sni[DOH_HOST_MAX];
    uint8_t raw[DOH_HTTP_RAW_MAX];
    uint8_t resp[DOH_WIRE_MAX];
} doh_conn;

typedef struct {
    doh_conn conns[DOH_POOL_SIZE];
    doh_job queue[DOH_QUEUE_DEPTH];
    uint32_t queue_head;
    uint32_t queue_tail;
    uint32_t queue_count;
    doh_comp comps[DOH_COMP_DEPTH];
    uint32_t comp_head;
    uint32_t comp_tail;
    uint32_t comp_count;
} doh_ctx;

static SemaphoreHandle_t s_mu = NULL;
static SemaphoreHandle_t s_log_mu = NULL;
static doh_ctx *s_ctx = NULL;

static bool s_supported = false;
static bool s_enabled = false;
static bool s_armed = false;
static volatile bool s_active_cache = false;
static doh_url s_url;
static char s_url_str[DOH_URL_MAX];
static uint32_t s_url_gen = 1;

static doh_health s_health;
static bool s_probe_inflight = false;
static uint32_t s_conns_up = 0;
static uint32_t s_ok = 0;
static uint32_t s_err = 0;
static uint32_t s_fallback = 0;
static bool s_cold_logged = false;
static bool s_warm_logged = false;
static bool s_alloc_installed = false;

/* ---------- logging ---------- */

static void doh_logf(const char *fmt, ...) {
    char buf[224];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (s_log_mu) {
        xSemaphoreTake(s_log_mu, portMAX_DELAY);
        Serial.print(buf);
        xSemaphoreGive(s_log_mu);
    } else {
        Serial.print(buf);
    }
}

/* ---------- custom mbedtls allocator (PSRAM when present) ---------- */

static void *doh_psram_calloc(size_t n, size_t size) {
    if (n == 0 || size == 0) return NULL;
    if (n > ((size_t)-1) / size) return NULL;
    size_t total = n * size;
    if (psramFound()) {
        void *p = heap_caps_calloc(1, total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (p) return p;
    }
    return calloc(n, size);
}

static void doh_psram_free(void *p) {
    if (!p) return;
    if (esp_ptr_external_ram(p))
        heap_caps_free(p);
    else
        free(p);
}

static void install_psram_allocator(void) {
    if (s_alloc_installed || !psramFound()) return;
    mbedtls_platform_set_calloc_free(doh_psram_calloc, doh_psram_free);
    s_alloc_installed = true;
}

/* ---------- TLS BIO (lwIP non-blocking fd + millis deadline) ---------- */

static int sock_wait(int fd, bool writable, uint32_t deadline_ms) {
    for (;;) {
        uint32_t now = millis();
        int32_t rem = (int32_t)(deadline_ms - now);
        if (rem <= 0) return 0;
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(fd, &fds);
        struct timeval tv;
        tv.tv_sec = rem / 1000;
        tv.tv_usec = (rem % 1000) * 1000;
        int rc = select(fd + 1, writable ? NULL : &fds, writable ? &fds : NULL,
                        NULL, &tv);
        if (rc > 0) return 1;
        if (rc == 0) return 0;
        if (errno == EINTR) continue;
        return -1;
    }
}

static int doh_bio_send(void *ctx, const unsigned char *buf, size_t len) {
    doh_tls_io *io = (doh_tls_io *)ctx;
    if (!io || io->fd < 0) return MBEDTLS_ERR_NET_INVALID_CONTEXT;
    for (;;) {
        int w = sock_wait(io->fd, true, io->deadline_ms);
        if (w == 0) return MBEDTLS_ERR_SSL_TIMEOUT;
        if (w < 0) return MBEDTLS_ERR_NET_SEND_FAILED;
        ssize_t n = send(io->fd, buf, len, 0);
        if (n > 0) return (int)n;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK ||
                      errno == EINTR))
            continue;
        return MBEDTLS_ERR_NET_SEND_FAILED;
    }
}

static int doh_bio_recv(void *ctx, unsigned char *buf, size_t len) {
    doh_tls_io *io = (doh_tls_io *)ctx;
    if (!io || io->fd < 0) return MBEDTLS_ERR_NET_INVALID_CONTEXT;
    for (;;) {
        int w = sock_wait(io->fd, false, io->deadline_ms);
        if (w == 0) return MBEDTLS_ERR_SSL_TIMEOUT;
        if (w < 0) return MBEDTLS_ERR_NET_RECV_FAILED;
        ssize_t n = recv(io->fd, buf, len, 0);
        if (n > 0) return (int)n;
        if (n == 0) return MBEDTLS_ERR_NET_CONN_RESET;
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            continue;
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }
}

/* ---------- connection/TLS helpers (worker-private) ---------- */

static void session_clear(doh_conn *c) {
    if (!c->session_valid) return;
    mbedtls_ssl_session_free(&c->session);
    mbedtls_ssl_session_init(&c->session);
    c->session_valid = false;
}

static void session_update(doh_conn *c) {
    if (!c->mbed_inited || !c->tls_up) return;
    if (c->session_valid) {
        mbedtls_ssl_session_free(&c->session);
    }
    mbedtls_ssl_session_init(&c->session);
    int r = mbedtls_ssl_get_session(&c->ssl, &c->session);
    if (r == 0) {
        c->session_valid = true;
    } else {
        c->session_valid = false;
    }
}

static uint32_t mark_tls_up(doh_conn *c) {
    xSemaphoreTake(s_mu, portMAX_DELAY);
    bool was = c->tls_up;
    c->tls_up = true;
    if (!was) s_conns_up++;
    uint32_t n = s_conns_up;
    xSemaphoreGive(s_mu);
    return n;
}

static uint32_t mark_tls_down(doh_conn *c) {
    xSemaphoreTake(s_mu, portMAX_DELAY);
    bool was = c->tls_up;
    c->tls_up = false;
    if (was && s_conns_up > 0) s_conns_up--;
    uint32_t n = s_conns_up;
    xSemaphoreGive(s_mu);
    return n;
}

/* Close the TLS context + socket. The saved mbedtls session is kept for
 * resumption unless the caller clears it. */
static void conn_close_tls(doh_conn *c, bool notify, const char *why) {
    bool had_tls = c->tls_up;
    if (c->ssl_inited) {
        if (notify && c->fd >= 0 && c->tls_up) {
            c->bio.fd = c->fd;
            c->bio.deadline_ms = millis() + 100u;
            (void)mbedtls_ssl_close_notify(&c->ssl);
        }
        mbedtls_ssl_free(&c->ssl);
        c->ssl_inited = false;
    }
    if (c->fd >= 0) {
        close(c->fd);
        c->fd = -1;
    }
    if (had_tls) {
        uint32_t n = mark_tls_down(c);
        if (why)
            doh_logf("[doh] TLS conn=%d down (%s) conns=%u\n", c->index, why,
                     (unsigned)n);
    } else {
        c->tls_up = false;
    }
}

static bool worker_mbed_init(doh_conn *c) {
    if (c->mbed_inited) return true;
    mbedtls_ssl_config_init(&c->conf);
    mbedtls_entropy_init(&c->entropy);
    mbedtls_ctr_drbg_init(&c->ctr_drbg);
    mbedtls_ssl_session_init(&c->session);
    const char *pers = "esp-adblock-doh";
    esp_err_t cr;
    int r = mbedtls_ctr_drbg_seed(&c->ctr_drbg, mbedtls_entropy_func,
                                  &c->entropy,
                                  (const unsigned char *)pers, strlen(pers));
    if (r != 0) {
        doh_logf("[doh] conn=%d rng seed failed (%d)\n", c->index, r);
        goto fail;
    }
    r = mbedtls_ssl_config_defaults(&c->conf, MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT);
    if (r != 0) {
        doh_logf("[doh] conn=%d ssl config failed (%d)\n", c->index, r);
        goto fail;
    }
    mbedtls_ssl_conf_authmode(&c->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_rng(&c->conf, mbedtls_ctr_drbg_random, &c->ctr_drbg);
    mbedtls_ssl_conf_session_tickets(&c->conf,
                                     MBEDTLS_SSL_SESSION_TICKETS_ENABLED);
#if defined(MBEDTLS_SSL_ALPN)
    static const char *alpn[] = {"http/1.1", NULL};
    mbedtls_ssl_conf_alpn_protocols(&c->conf, alpn);
#endif
    cr = esp_crt_bundle_attach(&c->conf);
    if (cr != ESP_OK) {
        doh_logf("[doh] conn=%d cert bundle attach failed (%d)\n", c->index,
                 (int)cr);
        goto fail;
    }
    c->mbed_inited = true;
    return true;

fail:
    mbedtls_ctr_drbg_free(&c->ctr_drbg);
    mbedtls_entropy_free(&c->entropy);
    mbedtls_ssl_config_free(&c->conf);
    return false;
}

static int tcp_connect_host(const doh_url *u, const char **reason) {
    char port[8];
    snprintf(port, sizeof(port), "%u", (unsigned)u->port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    int gr = getaddrinfo(u->host, port, &hints, &res);
    if (gr != 0 || !res) {
        *reason = "resolve";
        return -1;
    }
    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        int s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s < 0) continue;
        int fl = fcntl(s, F_GETFL, 0);
        if (fl >= 0) fcntl(s, F_SETFL, fl | O_NONBLOCK);
        int r = connect(s, ai->ai_addr, ai->ai_addrlen);
        if (r == 0) {
            fd = s;
            break;
        }
        if (errno == EINPROGRESS) {
            uint32_t dl = millis() + DOH_CONNECT_TIMEOUT_MS;
            int w = sock_wait(s, true, dl);
            if (w > 0) {
                int so_err = 0;
                socklen_t sl = sizeof(so_err);
                if (getsockopt(s, SOL_SOCKET, SO_ERROR, &so_err, &sl) == 0 &&
                    so_err == 0) {
                    fd = s;
                    break;
                }
            }
        }
        close(s);
    }
    freeaddrinfo(res);
    if (fd < 0) *reason = "connect";
    return fd;
}

static bool tls_connect(doh_conn *c, const doh_url *u, uint32_t gen,
                        const char **reason) {
    conn_close_tls(c, false, NULL);
    if (ESP.getFreeHeap() < DOH_MIN_FREE_HEAP_BYTES) {
        *reason = "heap_low";
        return false;
    }
    if (!worker_mbed_init(c)) {
        *reason = "tls_init";
        return false;
    }
    const char *cr = "connect";
    int fd = tcp_connect_host(u, &cr);
    if (fd < 0) {
        *reason = cr;
        return false;
    }
    c->fd = fd;
    c->url_gen = gen;
    c->bio.fd = fd;
    c->bio.deadline_ms = millis() + DOH_TLS_TIMEOUT_MS;
    mbedtls_ssl_init(&c->ssl);
    c->ssl_inited = true;
    int r = mbedtls_ssl_setup(&c->ssl, &c->conf);
    if (r != 0) {
        *reason = "tls_setup";
        conn_close_tls(c, false, NULL);
        return false;
    }
    snprintf(c->host_sni, sizeof(c->host_sni), "%s", u->host);
    r = mbedtls_ssl_set_hostname(&c->ssl, c->host_sni);
    if (r != 0) {
        *reason = "sni";
        conn_close_tls(c, false, NULL);
        return false;
    }
    bool resume_tried = false;
    if (c->session_valid) {
        if (mbedtls_ssl_set_session(&c->ssl, &c->session) == 0) {
            resume_tried = true;
        } else {
            session_clear(c);
        }
    }
    mbedtls_ssl_set_bio(&c->ssl, &c->bio, doh_bio_send, doh_bio_recv, NULL);
    for (;;) {
        r = mbedtls_ssl_handshake(&c->ssl);
        if (r == 0) break;
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE)
            continue;
        *reason = (r == MBEDTLS_ERR_SSL_TIMEOUT) ? "tls_timeout" : "tls";
        conn_close_tls(c, false, NULL);
        return false;
    }
    if (mbedtls_ssl_get_verify_result(&c->ssl) != 0) {
        *reason = "verify";
        conn_close_tls(c, false, NULL);
        return false;
    }
    uint32_t n = mark_tls_up(c);
    session_update(c);
    doh_logf("[doh] TLS up conn=%d host=%s %s conns=%u heap_free=%u "
             "psram_free=%u\n",
             c->index, c->host_sni, resume_tried ? "resume" : "fresh",
             (unsigned)n, (unsigned)ESP.getFreeHeap(),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    if (n >= DOH_POOL_SIZE) {
        doh_logf("[doh] pool open conns=%u heap_free=%u psram_free=%u\n",
                 (unsigned)n, (unsigned)ESP.getFreeHeap(),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    }
    if (ESP.getFreeHeap() < DOH_MIN_FREE_HEAP_BYTES) {
        doh_logf("[doh] heap guard: free=%u < %u with pool open; closing\n",
                 (unsigned)ESP.getFreeHeap(),
                 (unsigned)DOH_MIN_FREE_HEAP_BYTES);
        *reason = "heap_low";
        conn_close_tls(c, false, "heap_guard");
        return false;
    }
    return true;
}

static bool tls_write_all(doh_conn *c, const uint8_t *buf, size_t len,
                          uint32_t deadline_ms, const char **reason) {
    size_t off = 0;
    while (off < len) {
        c->bio.deadline_ms = deadline_ms;
        int r = mbedtls_ssl_write(&c->ssl, buf + off, len - off);
        if (r > 0) {
            off += (size_t)r;
            continue;
        }
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE)
            continue;
        *reason = (r == MBEDTLS_ERR_SSL_TIMEOUT) ? "timeout" : "send";
        return false;
    }
    return true;
}

static const char *http_rc_reason(doh_http_rc rc) {
    switch (rc) {
    case DOH_HTTP_ERR_STATUS: return "http_status";
    case DOH_HTTP_ERR_HEADERS: return "http_headers";
    case DOH_HTTP_ERR_LENGTH: return "http_length";
    case DOH_HTTP_ERR_CHUNKED: return "http_chunked";
    case DOH_HTTP_ERR_DNS: return "dns_wire";
    case DOH_HTTP_ERR_ID: return "dns_id";
    case DOH_HTTP_ERR_TOO_BIG: return "too_big";
    default: return "http";
    }
}

/* One HTTP/1.1 POST exchange on the current TLS connection. On success writes
 * the verbatim DNS wire response to c->resp and sets *resp_len. */
static bool http_exchange_once(doh_conn *c, const doh_job *job,
                               const doh_url *u, const char **reason,
                               bool *retryable, bool *want_close,
                               size_t *resp_len) {
    char hdr[512];
    int hn = doh_http_build_headers(u, job->req_len, hdr, sizeof(hdr));
    if (hn <= 0) {
        *reason = "http_build";
        *retryable = false;
        return false;
    }
    uint32_t send_dl = millis() + DOH_SEND_TIMEOUT_MS;
    if (!tls_write_all(c, (const uint8_t *)hdr, (size_t)hn, send_dl, reason)) {
        *retryable = true;
        return false;
    }
    if (!tls_write_all(c, job->req, job->req_len, send_dl, reason)) {
        *retryable = true;
        return false;
    }

    size_t got = 0;
    uint32_t resp_dl = millis() + DOH_RESPONSE_TIMEOUT_MS;
    for (;;) {
        if ((int32_t)(resp_dl - millis()) <= 0) {
            *reason = "timeout";
            *retryable = true;
            return false;
        }
        c->bio.deadline_ms = resp_dl;
        int r = mbedtls_ssl_read(&c->ssl, c->raw + got,
                                 sizeof(c->raw) - got);
        if (r > 0) {
            got += (size_t)r;
            size_t cap = job->max_resp;
            if (cap > DOH_WIRE_MAX) cap = DOH_WIRE_MAX;
            size_t outlen = 0;
            doh_http_info info;
            doh_http_rc pr = doh_http_parse_response(
                c->raw, got, job->req, job->req_len, c->resp, cap, &outlen,
                &info);
            if (pr == DOH_HTTP_OK) {
                *resp_len = outlen;
                *want_close = info.connection_close;
                *retryable = false;
                return true;
            }
            if (pr != DOH_HTTP_INCOMPLETE) {
                *reason = http_rc_reason(pr);
                *retryable = false;
                return false;
            }
            if (got >= sizeof(c->raw)) {
                *reason = "resp_too_big";
                *retryable = false;
                return false;
            }
            continue;
        }
        if (r == 0) {
            *reason = "eof";
            *retryable = true;
            return false;
        }
        if (r == MBEDTLS_ERR_SSL_WANT_READ ||
            r == MBEDTLS_ERR_SSL_WANT_WRITE)
            continue;
        if (r == MBEDTLS_ERR_SSL_TIMEOUT) {
            *reason = "timeout";
            *retryable = true;
            return false;
        }
        *reason = "tls_read";
        *retryable = true;
        return false;
    }
}

/* ---------- worker task ---------- */

static void worker_finish_job(doh_conn *c, bool ok, bool mark_health,
                              const char *reason, size_t resp_len,
                              uint32_t latency_ms) {
    xSemaphoreTake(s_mu, portMAX_DELAY);
    if (s_ctx && s_ctx->comp_count < DOH_COMP_DEPTH) {
        doh_comp *cp = &s_ctx->comps[s_ctx->comp_tail];
        cp->conn_index = c->index;
        cp->ref = c->job.ref;
        cp->cb = c->job.cb;
        cp->ok = ok;
        cp->probe = c->job.probe;
        cp->mark_health = mark_health;
        cp->from_worker = true;
        cp->latency_ms = latency_ms;
        cp->reason = reason ? reason : (ok ? NULL : "error");
        cp->len = (ok && resp_len <= DOH_WIRE_MAX) ? (uint16_t)resp_len : 0;
        if (ok && resp_len > 0 && resp_len <= DOH_WIRE_MAX)
            memcpy(cp->resp, c->resp, resp_len);
        s_ctx->comp_tail = (s_ctx->comp_tail + 1u) % DOH_COMP_DEPTH;
        s_ctx->comp_count++;
    } else if (s_ctx) {
        /* Completion ring full shouldn't happen (one slot per worker, 2x
         * slots); fail safe by marking the job failed via direct accounting
         * is not possible here, so log loudly. */
        doh_logf("[doh] completion ring full; dropping conn=%d\n", c->index);
    }
    c->state = CS_DONE;
    xSemaphoreGive(s_mu);
}

static void worker_process_job(doh_conn *c) {
    uint32_t start = millis();
    const char *reason = "error";
    size_t resp_len = 0;
    bool ok = false;

    if (ESP.getFreeHeap() < DOH_MIN_FREE_HEAP_BYTES) {
        reason = "heap_low";
    } else {
        doh_url u;
        uint32_t gen = 0;
        bool disabled = false;
        {
            xSemaphoreTake(s_mu, portMAX_DELAY);
            u = s_url;
            gen = s_url_gen;
            disabled = !(s_enabled && s_armed && s_active_cache);
            xSemaphoreGive(s_mu);
        }
        if (disabled) {
            reason = "inactive";
        } else {
            if (c->url_gen != gen) {
                if (c->tls_up) conn_close_tls(c, true, "url_changed");
                session_clear(c);
                c->url_gen = gen;
            }

            bool reused = c->tls_up;
            for (int attempt = 0; attempt < 2 && !ok; attempt++) {
                const char *er = "error";
                if (!c->tls_up) {
                    const char *cr = "connect";
                    if (!tls_connect(c, &u, gen, &cr)) {
                        reason = cr;
                        break;
                    }
                }
                bool retryable = false;
                bool want_close = false;
                if (http_exchange_once(c, &c->job, &u, &er, &retryable,
                                       &want_close, &resp_len)) {
                    session_update(c);
                    ok = true;
                    reason = NULL;
                    if (want_close) {
                        conn_close_tls(c, true, "server_close");
                    }
                    break;
                }
                reason = er;
                conn_close_tls(c, false, NULL);
                if (attempt == 0 && reused && retryable) {
                    reused = false;
                    continue;
                }
                break;
            }
        }
    }

    bool mark_health = !ok && strcmp(reason, "inactive") != 0 &&
                       strcmp(reason, "heap_low") != 0;
    worker_finish_job(c, ok, mark_health, reason, resp_len,
                      millis() - start);
}

static void doh_worker_task(void *arg) {
    doh_conn *c = (doh_conn *)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
        bool have_job = false;
        xSemaphoreTake(s_mu, portMAX_DELAY);
        if (c->state == CS_BUSY) have_job = true;
        xSemaphoreGive(s_mu);
        if (have_job) {
            worker_process_job(c);
            continue;
        }
        /* Idle: close TLS when DoH is disabled/disarmed or URL changed. */
        bool active = false;
        uint32_t gen = 0;
        if (s_mu) {
            xSemaphoreTake(s_mu, portMAX_DELAY);
            active = s_enabled && s_armed && s_active_cache;
            gen = s_url_gen;
            xSemaphoreGive(s_mu);
        }
        if (c->tls_up && (!active || c->url_gen != gen)) {
            conn_close_tls(c, active, !active ? "inactive" : "url_changed");
            if (c->url_gen != gen) {
                session_clear(c);
                c->url_gen = gen;
            }
        }
    }
}

/* ---------- public API ---------- */

bool doh_pool_active(void) {
    return s_ctx != NULL && s_supported && s_enabled && s_armed &&
           (WiFi.status() == WL_CONNECTED);
}

static bool load_config(void) {
    s_enabled = psramFound();
    if (!doh_url_parse(DOH_URL_DEFAULT, &s_url)) return false;
    doh_url_format(&s_url, s_url_str, sizeof(s_url_str));
    Preferences p;
    if (!p.begin(DOH_NVS_NS, true)) {
        doh_logf("[doh] NVS cfg unavailable; using defaults\n");
        return true;
    }
    bool need_write = false;
    if (p.isKey(DOH_NVS_ENABLED)) {
        s_enabled = p.getBool(DOH_NVS_ENABLED, s_enabled);
    } else {
        need_write = true;
    }
    if (p.isKey(DOH_NVS_URL)) {
        String us = p.getString(DOH_NVS_URL, "");
        doh_url parsed;
        if (doh_url_parse(us.c_str(), &parsed)) {
            s_url = parsed;
            doh_url_format(&s_url, s_url_str, sizeof(s_url_str));
        } else {
            doh_logf("[doh] invalid doh_url in NVS; resetting to default\n");
            need_write = true;
        }
    } else {
        need_write = true;
    }
    p.end();
    if (need_write) {
        Preferences w;
        if (w.begin(DOH_NVS_NS, false)) {
            w.putBool(DOH_NVS_ENABLED, s_enabled);
            w.putString(DOH_NVS_URL, s_url_str);
            w.end();
        }
    }
    return true;
}

void doh_init(bool arm_now) {
    if (!s_mu) s_mu = xSemaphoreCreateMutex();
    if (!s_log_mu) s_log_mu = xSemaphoreCreateMutex();
    if (!s_mu) {
        Serial.println("[doh] mutex allocation failed");
        return;
    }

    s_supported = psramFound();
    doh_health_init(&s_health);
    s_url_gen = 1;
    s_conns_up = 0;
    s_ok = s_err = s_fallback = 0;
    s_probe_inflight = false;
    s_cold_logged = s_warm_logged = false;
    if (!load_config()) {
        doh_logf("[doh] bad default URL\n");
    }
    if (!s_supported) s_enabled = false;
    s_armed = arm_now && (WiFi.status() == WL_CONNECTED);
    s_active_cache = s_enabled && s_armed && s_supported &&
                     (WiFi.status() == WL_CONNECTED);

    if (s_supported) {
        install_psram_allocator();
        s_ctx = (doh_ctx *)heap_caps_calloc(1, sizeof(doh_ctx),
                                            MALLOC_CAP_SPIRAM |
                                                MALLOC_CAP_8BIT);
        if (!s_ctx) {
            Serial.println(
                "[doh] PSRAM pool alloc failed; DoH disabled (plain only)");
            s_supported = false;
            s_enabled = false;
        } else {
            int created = 0;
            for (int i = 0; i < (int)DOH_POOL_SIZE; i++) {
                doh_conn *c = &s_ctx->conns[i];
                c->index = i;
                c->state = CS_IDLE;
                c->fd = -1;
                char name[12];
                snprintf(name, sizeof(name), "doh%d", i);
                BaseType_t tr = xTaskCreatePinnedToCoreWithCaps(
                    doh_worker_task, name, DOH_WORKER_STACK, c,
                    DOH_WORKER_PRIO, &c->task, tskNO_AFFINITY,
                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if (tr != pdPASS || !c->task) {
                    c->task = NULL;
                    c->state = CS_DEAD;
                    doh_logf("[doh] worker %d create FAILED\n", i);
                } else {
                    created++;
                }
            }
            if (created == 0) {
                Serial.println("[doh] no workers; DoH disabled");
                s_supported = false;
                s_enabled = false;
            } else {
                doh_logf("[doh] pool ready workers=%d pool=%u PSRAM\n",
                         created, (unsigned)DOH_POOL_SIZE);
            }
        }
    }

    if (!s_supported) {
        doh_logf("[doh] unsupported (no PSRAM; plain DNS only)\n");
    } else {
        doh_logf("[doh] config: enabled=%u armed=%u url=%s\n",
                 s_enabled ? 1u : 0u, s_armed ? 1u : 0u, s_url_str);
        if (s_enabled && !s_armed)
            doh_logf("[doh] idle during provisioning; arms on Wi-Fi connect\n");
    }
}

void doh_arm(void) {
    if (!s_mu) return;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    bool was = s_armed;
    s_armed = true;
    if (!was && s_enabled) {
        doh_health_init(&s_health);
        s_probe_inflight = false;
    }
    s_active_cache = s_enabled && s_armed && s_supported &&
                     (WiFi.status() == WL_CONNECTED);
    xSemaphoreGive(s_mu);
}

void doh_disarm(void) {
    if (!s_mu) return;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    s_armed = false;
    s_active_cache = false;
    xSemaphoreGive(s_mu);
    if (s_ctx) {
        for (int i = 0; i < (int)DOH_POOL_SIZE; i++) {
            if (s_ctx->conns[i].task)
                xTaskNotifyGive(s_ctx->conns[i].task);
        }
    }
}

doh_set_rc doh_set_config(bool enabled, const char *url) {
    if (enabled && !s_supported) return DOH_SET_PSRAM_REQUIRED;
    if (!s_mu) return DOH_SET_NVS_FAIL;
    doh_url parsed;
    char canonical[DOH_URL_MAX];
    xSemaphoreTake(s_mu, portMAX_DELAY);
    if (url) {
        if (!doh_url_parse(url, &parsed)) {
            xSemaphoreGive(s_mu);
            return DOH_SET_BAD_URL;
        }
        size_t n = doh_url_format(&parsed, canonical, sizeof(canonical));
        if (n == 0) {
            xSemaphoreGive(s_mu);
            return DOH_SET_BAD_URL;
        }
    } else {
        parsed = s_url;
        if (doh_url_format(&parsed, canonical, sizeof(canonical)) == 0) {
            xSemaphoreGive(s_mu);
            return DOH_SET_BAD_URL;
        }
    }
    bool url_changed = strcmp(canonical, s_url_str) != 0;
    xSemaphoreGive(s_mu);

    Preferences p;
    bool ok = false;
    if (p.begin(DOH_NVS_NS, false)) {
        size_t w1 = p.putBool(DOH_NVS_ENABLED, enabled);
        size_t w2 = url_changed ? p.putString(DOH_NVS_URL, canonical) : 1;
        p.end();
        ok = (w1 > 0 && w2 > 0);
    }
    if (!ok) return DOH_SET_NVS_FAIL;

    xSemaphoreTake(s_mu, portMAX_DELAY);
    bool was_enabled = s_enabled;
    s_enabled = enabled;
    if (url_changed) {
        s_url = parsed;
        snprintf(s_url_str, sizeof(s_url_str), "%s", canonical);
        s_url_gen++;
        doh_health_init(&s_health);
        s_probe_inflight = false;
    } else if (!was_enabled && enabled) {
        doh_health_init(&s_health);
        s_probe_inflight = false;
    }
    s_active_cache = s_enabled && s_armed && s_supported &&
                     (WiFi.status() == WL_CONNECTED);
    xSemaphoreGive(s_mu);

    doh_logf("[doh] config saved: enabled=%u url=%s\n", enabled ? 1u : 0u,
             canonical);
    if (s_ctx) {
        for (int i = 0; i < (int)DOH_POOL_SIZE; i++) {
            if (s_ctx->conns[i].task)
                xTaskNotifyGive(s_ctx->conns[i].task);
        }
    }
    return DOH_SET_OK;
}

void doh_get_info(doh_info *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    bool healthy = true;
    uint32_t backoff = DOH_BACKOFF_MIN_MS;
    bool enabled = false, armed = false;
    uint32_t conns = 0, ok = 0, err = 0, fb = 0;
    char url[DOH_URL_MAX] = "";
    bool supported = s_supported && s_ctx;
    if (s_mu) {
        xSemaphoreTake(s_mu, portMAX_DELAY);
        enabled = s_enabled;
        armed = s_armed;
        healthy = s_health.healthy;
        backoff = s_health.backoff_ms;
        conns = s_conns_up;
        ok = s_ok;
        err = s_err;
        fb = s_fallback;
        snprintf(url, sizeof(url), "%s", s_url_str);
        xSemaphoreGive(s_mu);
    }
    out->supported = supported;
    out->enabled = enabled;
    out->armed = armed;
    out->healthy = healthy;
    out->conns = conns;
    out->ok = ok;
    out->err = err;
    out->fallback = fb;
    out->backoff_ms = backoff;
    snprintf(out->url, sizeof(out->url), "%s", url);
    if (!supported)
        snprintf(out->state, sizeof(out->state), "unsupported");
    else if (!enabled)
        snprintf(out->state, sizeof(out->state), "disabled");
    else if (!armed || WiFi.status() != WL_CONNECTED)
        snprintf(out->state, sizeof(out->state), "idle");
    else
        snprintf(out->state, sizeof(out->state), "%s",
                 healthy ? "healthy" : "backoff");
}

doh_submit_rc doh_submit(const uint8_t *req, size_t len, size_t max_resp,
                         doh_done_cb cb, uint32_t ref) {
    if (!req || len == 0 || len > DOH_WIRE_MAX || !cb || !s_mu || !s_ctx)
        return DOH_SUBMIT_REJECTED;
    if (max_resp == 0 || max_resp > DOH_WIRE_MAX) max_resp = DOH_WIRE_MAX;
    if (WiFi.status() != WL_CONNECTED) return DOH_SUBMIT_REJECTED;

    xSemaphoreTake(s_mu, portMAX_DELAY);
    if (!s_supported || !s_enabled || !s_armed || !s_active_cache || !s_ctx) {
        xSemaphoreGive(s_mu);
        return DOH_SUBMIT_REJECTED;
    }
    uint32_t now = millis();
    bool is_probe = false;
    if (!s_health.healthy) {
        if (!doh_health_can_attempt(&s_health, now) || s_probe_inflight) {
            xSemaphoreGive(s_mu);
            return DOH_SUBMIT_REJECTED;
        }
        is_probe = true;
    }

    int idle = -1;
    for (int i = 0; i < (int)DOH_POOL_SIZE; i++) {
        if (s_ctx->conns[i].state == CS_IDLE && s_ctx->conns[i].task) {
            idle = i;
            break;
        }
    }
    if (idle >= 0) {
        doh_conn *c = &s_ctx->conns[idle];
        memset(&c->job, 0, sizeof(c->job));
        c->job.ref = ref;
        c->job.cb = cb;
        c->job.req_len = (uint16_t)len;
        c->job.max_resp = (uint16_t)max_resp;
        c->job.probe = is_probe;
        memcpy(c->job.req, req, len);
        c->state = CS_BUSY;
        if (is_probe) s_probe_inflight = true;
        TaskHandle_t th = c->task;
        xSemaphoreGive(s_mu);
        if (th) xTaskNotifyGive(th);
        return DOH_SUBMIT_RUNNING;
    }

    if (s_ctx->queue_count >= DOH_QUEUE_DEPTH) {
        xSemaphoreGive(s_mu);
        return DOH_SUBMIT_REJECTED;
    }
    doh_job *q = &s_ctx->queue[s_ctx->queue_tail];
    memset(q, 0, sizeof(*q));
    q->ref = ref;
    q->cb = cb;
    q->req_len = (uint16_t)len;
    q->max_resp = (uint16_t)max_resp;
    q->probe = is_probe;
    q->expire_ms = now + DOH_QUEUE_WAIT_MS;
    memcpy(q->req, req, len);
    s_ctx->queue_tail = (s_ctx->queue_tail + 1u) % DOH_QUEUE_DEPTH;
    s_ctx->queue_count++;
    if (is_probe) s_probe_inflight = true;
    xSemaphoreGive(s_mu);
    return DOH_SUBMIT_QUEUED;
}

void doh_note_fallback(void) {
    if (!s_mu) return;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    s_fallback++;
    xSemaphoreGive(s_mu);
}

void doh_poll(void) {
    if (!s_mu || !s_ctx) return;

    bool active = s_supported && s_enabled && s_armed &&
                  (WiFi.status() == WL_CONNECTED);
    xSemaphoreTake(s_mu, portMAX_DELAY);
    s_active_cache = active;
    xSemaphoreGive(s_mu);

    bool fail_queue = false;

    /* 1) Drain worker completions and invoke callbacks outside the mutex. */
    for (;;) {
        xSemaphoreTake(s_mu, portMAX_DELAY);
        if (s_ctx->comp_count == 0) {
            xSemaphoreGive(s_mu);
            break;
        }
        doh_comp *cp = &s_ctx->comps[s_ctx->comp_head];
        uint32_t ref = cp->ref;
        doh_done_cb cb = cp->cb;
        bool ok = cp->ok;
        bool probe = cp->probe;
        bool mark_health = cp->mark_health;
        uint32_t latency = cp->latency_ms;
        const char *reason = cp->reason;
        uint16_t len = cp->len;
        int ci = cp->conn_index;
        if (ci >= 0 && ci < (int)DOH_POOL_SIZE &&
            s_ctx->conns[ci].state == CS_DONE)
            s_ctx->conns[ci].state = CS_IDLE;

        bool healed = false;
        bool newly_bad = false;
        uint32_t retry_ms = 0;
        uint32_t conns_now = s_conns_up;
        if (ok) {
            healed = !s_health.healthy;
            doh_health_mark_ok(&s_health);
            s_probe_inflight = false;
            s_ok++;
            conns_now = s_conns_up;
        } else {
            s_err++;
            bool was_healthy = s_health.healthy;
            if (probe) s_probe_inflight = false;
            if (mark_health && (was_healthy || probe)) {
                doh_health_mark_fail(&s_health, millis());
                newly_bad = true;
                if (was_healthy) fail_queue = true;
                int32_t rem = (int32_t)(s_health.next_probe_ms - millis());
                retry_ms = rem > 0 ? (uint32_t)rem : 0;
            }
            conns_now = s_conns_up;
        }
        xSemaphoreGive(s_mu);

        if (newly_bad) {
            doh_logf("[doh] upstream failed (%s) -> plain fallback; "
                     "retry=%ums backoff=%ums\n",
                     reason ? reason : "error", (unsigned)retry_ms,
                     (unsigned)s_health.backoff_ms);
        }
        if (healed) {
            doh_logf("[doh] recovered (conns=%u)\n", (unsigned)conns_now);
        }
        if (ok) {
            if (!s_cold_logged) {
                s_cold_logged = true;
                doh_logf("[doh] cold query ok ms=%u len=%u conns=%u "
                         "heap_free=%u psram_free=%u\n",
                         (unsigned)latency, (unsigned)len,
                         (unsigned)conns_now, (unsigned)ESP.getFreeHeap(),
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
            } else if (!s_warm_logged) {
                s_warm_logged = true;
                doh_logf("[doh] warm query ok ms=%u len=%u conns=%u "
                         "heap_free=%u psram_free=%u\n",
                         (unsigned)latency, (unsigned)len,
                         (unsigned)conns_now, (unsigned)ESP.getFreeHeap(),
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
            }
        }

        if (cb && ok)
            cb(ref, cp->resp, len, true);
        else if (cb)
            cb(ref, NULL, 0, false);

        xSemaphoreTake(s_mu, portMAX_DELAY);
        s_ctx->comp_head = (s_ctx->comp_head + 1u) % DOH_COMP_DEPTH;
        s_ctx->comp_count--;
        xSemaphoreGive(s_mu);
    }

    /* 2) Health turned unhealthy: fail queued jobs immediately (fallback). */
    while (fail_queue) {
        xSemaphoreTake(s_mu, portMAX_DELAY);
        if (s_ctx->queue_count == 0) {
            xSemaphoreGive(s_mu);
            break;
        }
        doh_job *q = &s_ctx->queue[s_ctx->queue_head];
        uint32_t ref = q->ref;
        doh_done_cb cb = q->cb;
        bool probe = q->probe;
        s_ctx->queue_head = (s_ctx->queue_head + 1u) % DOH_QUEUE_DEPTH;
        s_ctx->queue_count--;
        if (probe) s_probe_inflight = false;
        s_err++;
        xSemaphoreGive(s_mu);
        if (cb) cb(ref, NULL, 0, false);
    }

    /* 3) Expire queued jobs after the 250 ms wait (pool busy, not unhealthy). */
    for (;;) {
        xSemaphoreTake(s_mu, portMAX_DELAY);
        if (s_ctx->queue_count == 0) {
            xSemaphoreGive(s_mu);
            break;
        }
        doh_job *q = &s_ctx->queue[s_ctx->queue_head];
        if ((int32_t)(millis() - q->expire_ms) < 0) {
            xSemaphoreGive(s_mu);
            break;
        }
        uint32_t ref = q->ref;
        doh_done_cb cb = q->cb;
        bool probe = q->probe;
        s_ctx->queue_head = (s_ctx->queue_head + 1u) % DOH_QUEUE_DEPTH;
        s_ctx->queue_count--;
        if (probe) s_probe_inflight = false;
        s_err++;
        xSemaphoreGive(s_mu);
        if (cb) cb(ref, NULL, 0, false);
    }

    /* 4) Dispatch queued jobs to idle persistent connections. */
    for (;;) {
        xSemaphoreTake(s_mu, portMAX_DELAY);
        if (s_ctx->queue_count == 0) {
            xSemaphoreGive(s_mu);
            break;
        }
        doh_job *q = &s_ctx->queue[s_ctx->queue_head];
        if (!s_health.healthy && !q->probe) {
            uint32_t ref = q->ref;
            doh_done_cb cb = q->cb;
            s_ctx->queue_head = (s_ctx->queue_head + 1u) % DOH_QUEUE_DEPTH;
            s_ctx->queue_count--;
            s_err++;
            xSemaphoreGive(s_mu);
            if (cb) cb(ref, NULL, 0, false);
            continue;
        }
        int idle = -1;
        for (int i = 0; i < (int)DOH_POOL_SIZE; i++) {
            if (s_ctx->conns[i].state == CS_IDLE &&
                s_ctx->conns[i].task) {
                idle = i;
                break;
            }
        }
        if (idle < 0) {
            xSemaphoreGive(s_mu);
            break;
        }
        doh_conn *c = &s_ctx->conns[idle];
        c->job = *q;
        c->state = CS_BUSY;
        s_ctx->queue_head = (s_ctx->queue_head + 1u) % DOH_QUEUE_DEPTH;
        s_ctx->queue_count--;
        TaskHandle_t th = c->task;
        xSemaphoreGive(s_mu);
        if (th) xTaskNotifyGive(th);
    }
}
