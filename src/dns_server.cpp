/* dns_server.c - lwIP UDP :53 engine: parse, block/forward/relay, ID rewrite, cache. */
#include "dns_server.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
/* Arduino's IPAddress.h declares INADDR_NONE/INADDR_ANY; lwIP also #defines them.
 * Clear the Arduino identifiers so lwIP's macros expand cleanly. */
#undef INADDR_NONE
#undef INADDR_ANY
#undef INADDR_BROADCAST
#undef INADDR_LOOPBACK

#include <lwip/sockets.h>
#include <lwip/inet.h>

#include "blocklist_lookup.h"
#include "blocklist_store.h"
#include "dns_parser.h"
#include "hash.h"
#include "tcp_relay.h"
#include "admin_http.h"
#include "board_config.h"
#include "doh.h"
#include "lru.h"

#include <string.h>

/* ---- Configuration ---- */
#ifndef ESPHOLE_UPSTREAM_IP
#define ESPHOLE_UPSTREAM_IP "1.1.1.1"
#endif
#define UPSTREAM_PORT 53
#define UDP_BUF_SIZE  1500
#define PENDING_SLOTS 128
#define CACHE_MAX_PKT 512
#define REPLY_TTL     60
#define CACHE_MIN_TTL 5            /* floor: never cache shorter than this (s) */
#define CACHE_MAX_TTL 3600         /* cap: never cache longer than this (s) */
#define PENDING_TIMEOUT_MS 4000
#define DOH_UDP_PENDING (DOH_POOL_SIZE + DOH_QUEUE_DEPTH)
#define DOH_PENDING_TIMEOUT_MS 16000

static dns_stats g_stats;

typedef struct {
    bool in_use;
    uint32_t token;
    uint32_t client_ip;     /* network order */
    uint16_t client_port;   /* network order */
    uint16_t orig_id;
    uint16_t qlen;
    uint32_t ts;
    uint8_t query[UDP_BUF_SIZE];
} doh_udp_pending;

static doh_udp_pending *g_doh_pending = NULL;
static uint32_t s_next_doh_token = 1;

typedef struct {
    uint16_t wire_id;       /* ID we put on the forwarded query */
    uint16_t orig_id;       /* client's original ID */
    uint32_t client_ip;     /* network order */
    uint16_t client_port;   /* network order */
    uint32_t ts;            /* millis() at insert */
    uint8_t  in_use;
} pending_slot;

typedef struct {
    lru_entry lru;                 /* eviction index (pure C helper operates on this) */
    uint16_t len;
    uint8_t  data[CACHE_MAX_PKT];
} cache_entry;

static pending_slot g_pending[PENDING_SLOTS];
static cache_entry *g_cache = NULL;   /* allocated in PSRAM if present, else internal SRAM */
static size_t g_cache_n = 0;          /* 512 with PSRAM, 96 without */
static uint32_t g_lru_clock = 0;

static int s_sock_client = -1;  /* listens on :53 */
static int s_sock_up = -1;      /* connected-ish upstream socket */
static struct sockaddr_in s_upstream;
static uint16_t s_next_wire_id = 1;

/* ---------- Pending table ---------- */
static pending_slot *pending_find(uint16_t wire_id) {
    for (int i = 0; i < PENDING_SLOTS; i++) {
        if (g_pending[i].in_use && g_pending[i].wire_id == wire_id) return &g_pending[i];
    }
    return NULL;
}

static pending_slot *pending_alloc(void) {
    uint32_t now = millis();
    pending_slot *oldest = NULL;
    /* First reclaim expired or free slots */
    for (int i = 0; i < PENDING_SLOTS; i++) {
        pending_slot *p = &g_pending[i];
        if (!p->in_use) return p;
        if ((uint32_t)(now - p->ts) > PENDING_TIMEOUT_MS) { p->in_use = 0; return p; }
        if (!oldest || (uint32_t)(p->ts - oldest->ts) < 0) oldest = p;
    }
    /* Evict oldest */
    if (oldest) oldest->in_use = 0;
    return oldest;
}

static uint16_t next_wire_id(void) {
    uint16_t id;
    do {
        id = s_next_wire_id++;
        if (s_next_wire_id == 0) s_next_wire_id = 1;
    } while (pending_find(id) != NULL);   /* ensure uniqueness among live entries */
    return id;
}

/* ---------- DoH pending table (PSRAM; 8 MB boards only) ---------- */
static doh_udp_pending *doh_pending_find(uint32_t token) {
    if (!g_doh_pending) return NULL;
    for (size_t i = 0; i < DOH_UDP_PENDING; i++) {
        if (g_doh_pending[i].in_use && g_doh_pending[i].token == token)
            return &g_doh_pending[i];
    }
    return NULL;
}

static doh_udp_pending *doh_pending_alloc(void) {
    if (!g_doh_pending) return NULL;
    for (size_t i = 0; i < DOH_UDP_PENDING; i++) {
        if (!g_doh_pending[i].in_use) return &g_doh_pending[i];
    }
    return NULL;
}

static uint32_t next_doh_token(void) {
    uint32_t tok;
    do {
        tok = s_next_doh_token++;
        if (s_next_doh_token == 0) s_next_doh_token = 1;
    } while (doh_pending_find(tok) != NULL);
    return tok;
}

/* ---------- Cache ---------- */
/* Thin adapter over the pure-C LRU helpers (lru.c): the entry array is a flat
 * array of cache_entry; lru_* operate on the embedded lru_entry at offset 0. */
static cache_entry *cache_find(uint64_t hash, uint16_t qtype) {
    if (!g_cache || g_cache_n == 0) return NULL;
    uint32_t now = millis();
    int idx = lru_find((lru_entry *)g_cache, g_cache_n, hash, qtype, now);
    if (idx < 0) return NULL;
    g_cache[idx].lru.last_used = ++g_lru_clock;
    return &g_cache[idx];
}

static cache_entry *cache_alloc(void) {
    if (!g_cache || g_cache_n == 0) return NULL;
    int idx = lru_alloc((lru_entry *)g_cache, g_cache_n, millis());
    if (idx < 0) return NULL;
    return &g_cache[idx];
}

static void cache_store_response(const uint8_t *reply, size_t len) {
    dns_query q;
    if (len > CACHE_MAX_PKT || dns_parse_query(reply, len, &q) != DNS_PARSE_OK)
        return;
    char norm[DNS_MAX_QNAME];
    size_t nlen = q.qname_len;
    if (nlen >= sizeof(norm)) return;
    memcpy(norm, q.qname, nlen + 1);
    uint64_t h = blocklist_hash_name(norm, nlen);
    uint32_t ttl_s = dns_min_ttl(reply, len, 30);
    if (ttl_s < CACHE_MIN_TTL) ttl_s = CACHE_MIN_TTL;
    if (ttl_s > CACHE_MAX_TTL) ttl_s = CACHE_MAX_TTL;
    cache_entry *ce = cache_alloc();
    if (!ce) return;
    ce->lru.hash = h;
    ce->lru.qtype = q.qtype;
    ce->lru.expire_ms = millis() + (ttl_s * 1000u);
    ce->len = (uint16_t)len;
    memcpy(ce->data, reply, len);
    ce->lru.in_use = 1;
    ce->lru.last_used = ++g_lru_clock;
}

/* ---------- Socket setup ---------- */
int dns_server_init(void) {
    memset(&g_stats, 0, sizeof(g_stats));
    memset(g_pending, 0, sizeof(g_pending));

    /* Cache size follows the ACTUAL detected PSRAM (runtime, not the flag):
     *   PSRAM present -> 512 entries in PSRAM (C5/S3 unchanged)
     *   no PSRAM      -> 96 entries from internal SRAM (bounded ~50 KB) */
    uint32_t psram_bytes = psramFound() ? (uint32_t)ESP.getPsramSize() : 0u;
    g_cache_n = board_cache_entries_for(psram_bytes);
    const size_t cache_bytes = sizeof(cache_entry) * g_cache_n;
    const char *cache_where = "PSRAM";
    if (psram_bytes > 0) {
        g_cache = (cache_entry *)heap_caps_malloc(cache_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (!g_cache) {
        if (!g_cache_n) g_cache_n = board_cache_entries_for(0);
        const size_t sram_bytes = sizeof(cache_entry) * g_cache_n;
        g_cache = (cache_entry *)heap_caps_malloc(sram_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        cache_where = "SRAM";
    }
    if (g_cache) {
        memset(g_cache, 0, sizeof(cache_entry) * g_cache_n);
        Serial.printf("[cache] %u entries x %u B = %u B in %s (psram=%u)\n",
                      (unsigned)g_cache_n, (unsigned)sizeof(cache_entry),
                      (unsigned)(sizeof(cache_entry) * g_cache_n), cache_where,
                      (unsigned)psram_bytes);
    } else {
        Serial.println("[cache] allocation FAILED; running uncached");
    }

    /* DoH UDP pending slots (original query retained for plain fallback) live
     * in PSRAM and only exist on 8 MB boards. */
    if (psram_bytes > 0) {
        g_doh_pending = (doh_udp_pending *)heap_caps_calloc(
            DOH_UDP_PENDING, sizeof(doh_udp_pending),
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (g_doh_pending) {
            Serial.printf("[doh] UDP pending slots=%u (%u B PSRAM)\n",
                          (unsigned)DOH_UDP_PENDING,
                          (unsigned)(DOH_UDP_PENDING * sizeof(doh_udp_pending)));
        } else {
            Serial.println("[doh] UDP pending alloc FAILED; DoH will fall back");
        }
    }

    s_sock_client = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_sock_client < 0) {
        Serial.printf("[dns] client socket failed: %d\n", errno);
        return -1;
    }
    int one = 1;
    setsockopt(s_sock_client, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in bind_addr;
    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(53);
    bind_addr.sin_addr.s_addr = IPADDR_ANY;
    if (bind(s_sock_client, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        Serial.printf("[dns] bind :53 failed: %d\n", errno);
        close(s_sock_client);
        s_sock_client = -1;
        return -1;
    }

    s_sock_up = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_sock_up < 0) {
        Serial.printf("[dns] upstream socket failed: %d\n", errno);
        return -1;
    }
    memset(&s_upstream, 0, sizeof(s_upstream));
    s_upstream.sin_family = AF_INET;
    s_upstream.sin_port = htons(UPSTREAM_PORT);
    inet_pton(AF_INET, ESPHOLE_UPSTREAM_IP, &s_upstream.sin_addr);

    Serial.printf("[dns] listening on UDP :53, upstream %s:%d\n", ESPHOLE_UPSTREAM_IP, UPSTREAM_PORT);
    return 0;
}

/* ---------- Reply helpers ---------- */
static void send_to_client(const uint8_t *buf, size_t len,
                           const struct sockaddr_in *to) {
    sendto(s_sock_client, buf, len, 0, (const struct sockaddr *)to, sizeof(*to));
}

static void handle_blocked(const uint8_t *req, size_t reqlen, const dns_query *q,
                           const struct sockaddr_in *from) {
    static uint8_t reply[UDP_BUF_SIZE];
    dns_sink_kind kind = dns_sink_for_type(q->qtype);
    size_t n = dns_forge_reply(req, reqlen, q, kind, 0, reply, sizeof(reply), REPLY_TTL);
    if (n) {
        send_to_client(reply, n, from);
        g_stats.blocked++;
    }
}

/* Forward an original query to the plain DNS upstream with a fresh wire ID.
 * `already_counted` keeps g_stats.forwarded from double-counting a query that
 * was first admitted to DoH and later fell back to plain. */
static void plain_forward(const uint8_t *buf, size_t len, uint16_t orig_id,
                          uint32_t client_ip, uint16_t client_port,
                          bool already_counted) {
    static uint8_t fwd[UDP_BUF_SIZE];
    if (len > sizeof(fwd)) { g_stats.errors++; return; }
    pending_slot *ps = pending_alloc();
    if (!ps) { g_stats.errors++; return; }

    memcpy(fwd, buf, len);
    uint16_t wire = next_wire_id();
    dns_set_id(fwd, len, wire);

    ps->wire_id = wire;
    ps->orig_id = orig_id;
    ps->client_ip = client_ip;
    ps->client_port = client_port;
    ps->ts = millis();
    ps->in_use = 1;

    int sent = sendto(s_sock_up, fwd, len, 0,
                      (struct sockaddr *)&s_upstream, sizeof(s_upstream));
    if (sent < 0) {
        ps->in_use = 0;
        g_stats.errors++;
        return;
    }
    if (!already_counted) g_stats.forwarded++;
}

/* DoH completion callback (main loop via doh_poll). On success the response
 * bytes are sent verbatim (client ID preserved); on failure the saved original
 * query is forwarded to plain DNS. */
static void doh_udp_callback(uint32_t token, const uint8_t *resp, size_t len,
                             bool ok) {
    doh_udp_pending *dp = doh_pending_find(token);
    if (!dp) return;

    struct sockaddr_in to;
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = dp->client_ip;
    to.sin_port = dp->client_port;

    if (ok && resp && len >= DNS_HDR_LEN && len <= UDP_BUF_SIZE) {
        send_to_client(resp, len, &to);
        g_stats.forwarded_ok++;
        cache_store_response(resp, len);
        dp->in_use = false;
        return;
    }

    uint16_t orig_id = dp->orig_id;
    uint16_t cport = dp->client_port;
    uint32_t cip = dp->client_ip;
    size_t qlen = dp->qlen;
    doh_note_fallback();
    plain_forward(dp->query, qlen, orig_id, cip, cport, true);
    dp->in_use = false;
}

/* ---------- Main query handling ---------- */
static void handle_query(const uint8_t *buf, size_t len,
                         const struct sockaddr_in *from) {
    dns_query q;
    int pr = dns_parse_query(buf, len, &q);
    if (pr != DNS_PARSE_OK) {
        g_stats.errors++;
        return;
    }
    g_stats.queries++;

    char norm[DNS_MAX_QNAME];
    size_t nlen = q.qname_len;
    if (nlen >= sizeof(norm)) nlen = sizeof(norm) - 1;
    memcpy(norm, q.qname, nlen);
    norm[nlen] = '\0';
    /* q.qname already lowercased and dot-stripped, but normalize again is cheap */
    nlen = qname_normalize(norm, strlen(norm), sizeof(norm));
    if (nlen == (size_t)-1) { g_stats.errors++; return; }
    norm[nlen] = '\0';

    /* 1) Firefox DoH canary -> NXDOMAIN, before blocklist */
    if (dns_is_doh_canary(&q)) {
        static uint8_t reply[UDP_BUF_SIZE];
        size_t r = dns_forge_reply(buf, len, &q, DNS_SINK_NODATA, 3, reply, sizeof(reply), REPLY_TTL);
        if (r) { send_to_client(reply, r, from); g_stats.blocked++; }
        return;
    }

    /* 2) Blocklist suffix match */
    if (blocklist_store_lookup_suffix(norm)) {
        handle_blocked(buf, len, &q, from);
        return;
    }

    /* 3) Cache lookup */
    uint64_t h = blocklist_hash_name(norm, nlen);
    cache_entry *ce = cache_find(h, q.qtype);
    if (ce) {
        static uint8_t reply[CACHE_MAX_PKT];
        memcpy(reply, ce->data, ce->len);
        dns_set_id(reply, ce->len, q.id);  /* restore client's ID */
        send_to_client(reply, ce->len, from);
        g_stats.cached++;
        return;
    }

    /* 4) Upstream: DoH when active/healthy, else plain with a fresh wire ID */
    if (doh_pool_active()) {
        doh_udp_pending *dp = doh_pending_alloc();
        if (dp) {
            uint32_t tok = next_doh_token();
            dp->token = tok;
            dp->orig_id = q.id;
            dp->client_ip = from->sin_addr.s_addr;
            dp->client_port = from->sin_port;
            dp->qlen = (uint16_t)len;
            dp->ts = millis();
            memcpy(dp->query, buf, len);
            dp->in_use = true;
            doh_submit_rc rc =
                doh_submit(buf, len, UDP_BUF_SIZE, doh_udp_callback, tok);
            if (rc != DOH_SUBMIT_REJECTED) {
                g_stats.forwarded++;
                return;
            }
            dp->in_use = false;
        }
        /* Active but unhealthy, pool/queue full or pending table full. */
        doh_note_fallback();
    }
    plain_forward(buf, len, q.id, from->sin_addr.s_addr, from->sin_port,
                  false);
}

/* ---------- Upstream reply ---------- */
static void handle_upstream(const uint8_t *buf, size_t len) {
    if (len < DNS_HDR_LEN) { g_stats.errors++; return; }
    uint16_t wire = dns_get_id(buf, len);
    pending_slot *ps = pending_find(wire);
    if (!ps) return;   /* stray / late reply */

    struct sockaddr_in to;
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = ps->client_ip;
    to.sin_port = ps->client_port;

    static uint8_t reply[UDP_BUF_SIZE];
    if (len > sizeof(reply)) len = sizeof(reply);
    memcpy(reply, buf, len);
    dns_set_id(reply, len, ps->orig_id);   /* restore original transaction ID */
    send_to_client(reply, len, &to);
    g_stats.forwarded_ok++;

    /* Cache: parse the question to compute the key; honour the real answer TTL
     * via dns_min_ttl, clamped to [CACHE_MIN_TTL, CACHE_MAX_TTL] seconds. */
    cache_store_response(reply, len);
    ps->in_use = 0;
}

/* ---------- Event loop ---------- */
static void doh_pending_expire(uint32_t now) {
    if (!g_doh_pending) return;
    for (size_t i = 0; i < DOH_UDP_PENDING; i++) {
        doh_udp_pending *dp = &g_doh_pending[i];
        if (!dp->in_use) continue;
        if ((uint32_t)(now - dp->ts) <= DOH_PENDING_TIMEOUT_MS) continue;
        /* Safety net if a worker completion was somehow lost: fall back. */
        uint16_t orig_id = dp->orig_id;
        uint16_t cport = dp->client_port;
        uint32_t cip = dp->client_ip;
        size_t qlen = dp->qlen;
        doh_note_fallback();
        plain_forward(dp->query, qlen, orig_id, cip, cport, true);
        dp->in_use = false;
    }
}

void dns_server_poll(void) {
    doh_poll(); /* drain DoH completions / queue + 250 ms fallback timer */
    if (s_sock_client < 0 || s_sock_up < 0) return;
    doh_pending_expire(millis());

    fd_set rfds, wfds;
    FD_ZERO(&rfds);
    FD_ZERO(&wfds);
    if (s_sock_client >= 0) FD_SET(s_sock_client, &rfds);
    if (s_sock_up >= 0) FD_SET(s_sock_up, &rfds);

    int maxfd = (s_sock_client > s_sock_up ? s_sock_client : s_sock_up) + 1;

    /* TCP:53 relay and admin HTTP add their fds and may raise maxfd. */
    int t = tcp_relay_fdset(&rfds, &wfds);
    if (t > maxfd) maxfd = t + 1;
    t = admin_http_fdset(&rfds, &wfds);
    if (t > maxfd) maxfd = t + 1;

    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 20000;   /* 20 ms */

    int rc = select(maxfd, &rfds, &wfds, NULL, &tv);
    if (rc < 0) return;
    if (rc == 0) return;

    static uint8_t rbuf[UDP_BUF_SIZE];

    if (FD_ISSET(s_sock_client, &rfds)) {
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        int n = recvfrom(s_sock_client, rbuf, sizeof(rbuf), 0, (struct sockaddr *)&from, &fl);
        if (n > 0) handle_query(rbuf, (size_t)n, &from);
    }

    if (FD_ISSET(s_sock_up, &rfds)) {
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        int n = recvfrom(s_sock_up, rbuf, sizeof(rbuf), 0, (struct sockaddr *)&from, &fl);
        if (n > 0) handle_upstream(rbuf, (size_t)n);
    }

    /* Service TCP relay and admin HTTP with the same readiness sets. */
    fd_set r2 = rfds, w2 = wfds;
    tcp_relay_poll(&r2, &w2);
    admin_http_poll(&rfds, &wfds);
}

void dns_server_stats(dns_stats *out) {
    if (out) *out = g_stats;
}
