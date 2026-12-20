/* doh_proto.c - Pure C17 DoH URL/HTTP/health/admission helpers (host-testable). */
#include "doh_proto.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static bool host_label_ok(const char *s, size_t n) {
    if (n == 0 || n > 63) return false;
    if (s[0] == '-' || s[n - 1] == '-') return false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
            return false;
    }
    return true;
}

bool doh_url_parse(const char *url, doh_url *out) {
    if (!url || !out) return false;
    memset(out, 0, sizeof(*out));
    size_t ulen = strlen(url);
    if (ulen <= 8 || ulen >= DOH_URL_MAX) return false;
    if (strncmp(url, "https://", 8) != 0) return false;

    const char *a = url + 8;
    const char *slash = strchr(a, '/');
    size_t alen = slash ? (size_t)(slash - a) : strlen(a);
    if (alen == 0) return false;

    /* Reject userinfo / IPv6 brackets / multiple colons; allow host[:port]. */
    const char *colon = NULL;
    for (size_t i = 0; i < alen; i++) {
        char c = a[i];
        if (c == '@' || c == '[' || c == ']') return false;
        if (c == ':') {
            if (colon) return false;
            colon = a + i;
        }
    }
    size_t hlen = colon ? (size_t)(colon - a) : alen;
    if (hlen == 0 || hlen >= DOH_HOST_MAX) return false;

    /* Lowercase + validate hostname labels. */
    for (size_t i = 0; i < hlen; i++) {
        char c = a[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        out->host[i] = c;
    }
    out->host[hlen] = '\0';
    size_t start = 0;
    for (size_t i = 0; i <= hlen; i++) {
        if (i == hlen || out->host[i] == '.') {
            if (!host_label_ok(out->host + start, i - start)) return false;
            start = i + 1;
        }
    }

    out->port = 443;
    if (colon) {
        const char *p = colon + 1;
        size_t plen = alen - (size_t)(p - a);
        if (plen == 0 || plen > 5) return false;
        uint32_t v = 0;
        for (size_t i = 0; i < plen; i++) {
            if (p[i] < '0' || p[i] > '9') return false;
            v = v * 10u + (uint32_t)(p[i] - '0');
        }
        if (v == 0 || v > 65535u) return false;
        out->port = (uint16_t)v;
    }

    const char *path = slash ? slash : "/";
    size_t pathlen = strlen(path);
    if (pathlen == 0 || pathlen >= DOH_PATH_MAX) return false;
    if (path[0] != '/') return false;
    for (size_t i = 0; i < pathlen; i++) {
        unsigned char c = (unsigned char)path[i];
        if (c <= 0x20u || c > 0x7eu || c == '"' || c == '\\' || c == '<' ||
            c == '>' || c == '#')
            return false;
    }
    memcpy(out->path, path, pathlen + 1);
    return true;
}

static int host_port(char *out, size_t cap, const doh_url *u) {
    if (u->port == 443)
        return snprintf(out, cap, "%s", u->host);
    return snprintf(out, cap, "%s:%u", u->host, (unsigned)u->port);
}

size_t doh_url_format(const doh_url *u, char *out, size_t cap) {
    if (!u || !out || cap == 0 || !u->host[0] || u->port == 0 ||
        u->path[0] != '/')
        return 0;
    int n;
    if (u->port == 443)
        n = snprintf(out, cap, "https://%s%s", u->host, u->path);
    else
        n = snprintf(out, cap, "https://%s:%u%s", u->host, (unsigned)u->port,
                     u->path);
    if (n <= 0 || (size_t)n >= cap) return 0;
    return (size_t)n;
}

int doh_http_build_headers(const doh_url *u, size_t body_len, char *out,
                           size_t cap) {
    if (!u || !out || cap == 0 || !u->host[0] || u->path[0] != '/' ||
        u->port == 0)
        return -1;
    char hostarg[DOH_HOST_MAX + 8];
    int hn = host_port(hostarg, sizeof(hostarg), u);
    if (hn <= 0 || (size_t)hn >= sizeof(hostarg)) return -1;
    int n = snprintf(out, cap,
                     "POST %s HTTP/1.1\r\n"
                     "Host: %s\r\n"
                     "Content-Type: application/dns-message\r\n"
                     "Accept: application/dns-message\r\n"
                     "Content-Length: %zu\r\n"
                     "Connection: keep-alive\r\n"
                     "\r\n",
                     u->path, hostarg, body_len);
    if (n <= 0 || (size_t)n >= cap) return -1;
    return n;
}

bool doh_wire_response_valid(const uint8_t *req, size_t req_len,
                             const uint8_t *resp, size_t resp_len) {
    if (!req || !resp || req_len < 2 || resp_len < 12) return false;
    if (resp[2] & 0x80u) {
        /* QR=1: this is a response. */
    } else {
        return false;
    }
    return resp[0] == req[0] && resp[1] == req[1];
}

static const uint8_t *find_bytes(const uint8_t *h, size_t n, const char *needle,
                                 size_t nl) {
    if (n < nl) return NULL;
    for (size_t i = 0; i + nl <= n; i++) {
        if (memcmp(h + i, needle, nl) == 0) return h + i;
    }
    return NULL;
}

static bool ci_contains(const uint8_t *s, size_t n, const char *needle) {
    size_t nl = strlen(needle);
    if (nl == 0 || n < nl) return false;
    for (size_t i = 0; i + nl <= n; i++) {
        size_t j = 0;
        while (j < nl && tolower((unsigned char)s[i + j]) ==
                            (unsigned char)needle[j])
            j++;
        if (j == nl) return true;
    }
    return false;
}

static bool parse_decimal(const uint8_t *s, size_t n, size_t *out) {
    if (n == 0) return false;
    size_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        size_t d = (size_t)(s[i] - '0');
        if (v > (SIZE_MAX - d) / 10) return false;
        v = v * 10 + d;
    }
    *out = v;
    return true;
}

static int hexval(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static doh_http_rc finish_body(const uint8_t *req, size_t req_len,
                               const uint8_t *body, size_t body_len,
                               uint8_t *out, size_t out_cap, size_t *out_len) {
    if (body_len < 12) return DOH_HTTP_ERR_DNS;
    if (body_len > out_cap) return DOH_HTTP_ERR_TOO_BIG;
    if (req_len < 2) return DOH_HTTP_ERR_ID;
    if (body[0] != req[0] || body[1] != req[1]) return DOH_HTTP_ERR_ID;
    if (!(body[2] & 0x80u)) return DOH_HTTP_ERR_DNS;
    memcpy(out, body, body_len);
    if (out_len) *out_len = body_len;
    return DOH_HTTP_OK;
}

doh_http_rc doh_http_parse_response(const uint8_t *raw, size_t raw_len,
                                    const uint8_t *req_wire, size_t req_len,
                                    uint8_t *out, size_t out_cap,
                                    size_t *out_len, doh_http_info *info) {
    if (out_len) *out_len = 0;
    if (!raw || !req_wire || !out) return DOH_HTTP_ERR_HEADERS;
    doh_http_info local;
    memset(&local, 0, sizeof(local));
    if (info) memset(info, 0, sizeof(*info));

    const uint8_t *hdr_end = find_bytes(raw, raw_len, "\r\n\r\n", 4);
    if (!hdr_end) {
        if (info) *info = local;
        return DOH_HTTP_INCOMPLETE;
    }
    size_t body_off = (size_t)(hdr_end - raw) + 4;

    /* Status line: HTTP/1.x NNN ... */
    if (raw_len < 12 || memcmp(raw, "HTTP/1.", 7) != 0 ||
        raw[8] != ' ' || raw[9] < '1' || raw[9] > '5' ||
        raw[10] < '0' || raw[10] > '9' || raw[11] < '0' || raw[11] > '9') {
        if (info) *info = local;
        return DOH_HTTP_ERR_STATUS;
    }
    int status = (raw[9] - '0') * 100 + (raw[10] - '0') * 10 + (raw[11] - '0');
    local.status = status;
    bool http10 = raw[7] == '0';
    bool keep_alive_seen = false;

    const uint8_t *p = raw + 12;
    const uint8_t *end = hdr_end;
    const uint8_t *scan_end = hdr_end + 2; /* include CRLF ending the last line */
    /* Skip to end of status line. */
    const uint8_t *eol =
        find_bytes(p, (size_t)(scan_end - p), "\r\n", 2);
    if (!eol) {
        if (info) *info = local;
        return DOH_HTTP_ERR_HEADERS;
    }
    p = eol + 2;

    while (p < end) {
        const uint8_t *le =
            find_bytes(p, (size_t)(scan_end - p), "\r\n", 2);
        if (!le) {
            if (info) *info = local;
            return DOH_HTTP_ERR_HEADERS;
        }
        size_t llen = (size_t)(le - p);
        const uint8_t *colon = NULL;
        for (size_t i = 0; i < llen; i++) {
            if (p[i] == ':') {
                colon = p + i;
                break;
            }
        }
        if (colon) {
            size_t nlen = (size_t)(colon - p);
            const uint8_t *v = colon + 1;
            while (v < le && (*v == ' ' || *v == '\t')) v++;
            size_t vlen = (size_t)(le - v);
            if (nlen == 14 && ci_contains(p, nlen, "content-length")) {
                while (vlen > 0 && (v[vlen - 1] == ' ' || v[vlen - 1] == '\t'))
                    vlen--;
                size_t cl = 0;
                if (!parse_decimal(v, vlen, &cl)) {
                    if (info) *info = local;
                    return DOH_HTTP_ERR_HEADERS;
                }
                local.has_content_length = true;
                local.content_length = cl;
            } else if (nlen == 17 &&
                       ci_contains(p, nlen, "transfer-encoding")) {
                if (ci_contains(v, vlen, "chunked")) local.chunked = true;
            } else if (nlen == 10 && ci_contains(p, nlen, "connection")) {
                if (ci_contains(v, vlen, "close")) local.connection_close = true;
                if (ci_contains(v, vlen, "keep-alive"))
                    keep_alive_seen = true;
            }
        }
        p = le + 2;
    }
    if (http10 && !keep_alive_seen) local.connection_close = true;
    if (local.connection_close && keep_alive_seen && !http10) {
        /* Both tokens, close wins (conservative). */
        local.connection_close = true;
    }
    if (info) *info = local;

    if (status != 200) return DOH_HTTP_ERR_STATUS;

    const uint8_t *body = raw + body_off;
    size_t avail = raw_len - body_off;

    if (local.chunked) {
        size_t pos = 0;
        /* Decode into out without altering raw. */
        size_t wrote = 0;
        for (;;) {
            const uint8_t *crlf = find_bytes(body + pos, avail - pos, "\r\n", 2);
            if (!crlf) return DOH_HTTP_INCOMPLETE;
            size_t line_len = (size_t)(crlf - (body + pos));
            if (line_len == 0) return DOH_HTTP_ERR_CHUNKED;
            size_t hex_end = 0;
            while (hex_end < line_len && body[pos + hex_end] != ';')
                hex_end++;
            if (hex_end == 0) return DOH_HTTP_ERR_CHUNKED;
            size_t csize = 0;
            for (size_t i = 0; i < hex_end; i++) {
                int hv = hexval(body[pos + i]);
                if (hv < 0) return DOH_HTTP_ERR_CHUNKED;
                if (csize > (SIZE_MAX - (size_t)hv) / 16)
                    return DOH_HTTP_ERR_CHUNKED;
                csize = csize * 16 + (size_t)hv;
            }
            pos = (size_t)(crlf - body) + 2;
            if (csize == 0) {
                /* Trailer section ends with an empty line. */
                for (;;) {
                    if (avail - pos < 2) return DOH_HTTP_INCOMPLETE;
                    if (body[pos] == '\r' && body[pos + 1] == '\n') {
                        return finish_body(req_wire, req_len, out, wrote, out,
                                           out_cap, out_len);
                    }
                    const uint8_t *t =
                        find_bytes(body + pos, avail - pos, "\r\n", 2);
                    if (!t) return DOH_HTTP_INCOMPLETE;
                    pos = (size_t)(t - body) + 2;
                }
            }
            if (csize > out_cap - wrote) return DOH_HTTP_ERR_TOO_BIG;
            if (avail - pos < csize) return DOH_HTTP_INCOMPLETE;
            if (avail - pos < csize + 2) return DOH_HTTP_INCOMPLETE;
            memcpy(out + wrote, body + pos, csize);
            wrote += csize;
            pos += csize;
            if (body[pos] != '\r' || body[pos + 1] != '\n')
                return DOH_HTTP_ERR_CHUNKED;
            pos += 2;
        }
    }

    if (!local.has_content_length) return DOH_HTTP_ERR_LENGTH;
    if (local.content_length > out_cap) return DOH_HTTP_ERR_TOO_BIG;
    if (avail < local.content_length) return DOH_HTTP_INCOMPLETE;
    return finish_body(req_wire, req_len, body, local.content_length, out,
                       out_cap, out_len);
}

/* ---- Health / backoff ---- */

void doh_health_init(doh_health *h) {
    if (!h) return;
    h->healthy = true;
    h->backoff_ms = DOH_BACKOFF_MIN_MS;
    h->next_probe_ms = 0;
    h->fails = 0;
}

bool doh_health_can_attempt(const doh_health *h, uint32_t now_ms) {
    if (!h) return false;
    if (h->healthy) return true;
    return (int32_t)(now_ms - h->next_probe_ms) >= 0;
}

void doh_health_mark_ok(doh_health *h) {
    if (!h) return;
    h->healthy = true;
    h->backoff_ms = DOH_BACKOFF_MIN_MS;
    h->next_probe_ms = 0;
    h->fails = 0;
}

void doh_health_mark_fail(doh_health *h, uint32_t now_ms) {
    if (!h) return;
    h->fails++;
    h->healthy = false;
    h->next_probe_ms = now_ms + h->backoff_ms;
    if (h->backoff_ms < DOH_BACKOFF_MAX_MS) {
        if (h->backoff_ms > DOH_BACKOFF_MAX_MS / 2)
            h->backoff_ms = DOH_BACKOFF_MAX_MS;
        else
            h->backoff_ms *= 2u;
    }
}

const char *doh_health_state(const doh_health *h) {
    return (h && h->healthy) ? "healthy" : "backoff";
}

/* ---- Pool admission ---- */

doh_admit_rc doh_pool_admit(unsigned busy, unsigned pool_size,
                            uint32_t waited_ms, bool queue_room) {
    if (busy < pool_size) return DOH_ADMIT_RUN;
    if (waited_ms >= DOH_QUEUE_WAIT_MS || !queue_room) return DOH_ADMIT_FALLBACK;
    return DOH_ADMIT_QUEUE;
}
