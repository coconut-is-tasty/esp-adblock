/* serial_proto.c - Pure C17 tokenizer + formatter for the serial protocol. */
#include "serial_proto.h"

#include <string.h>

sp_cmd_id sp_lookup_verb(const char *verb) {
    if (!verb) return SP_CMD_UNKNOWN;
    if (strcmp(verb, "PING") == 0) return SP_CMD_PING;
    if (strcmp(verb, "STATS") == 0) return SP_CMD_STATS;
    if (strcmp(verb, "WIFI_GET") == 0) return SP_CMD_WIFI_GET;
    if (strcmp(verb, "WIFI_SET") == 0) return SP_CMD_WIFI_SET;
    if (strcmp(verb, "WIFI_SET_STATIC") == 0) return SP_CMD_WIFI_SET_STATIC;
    if (strcmp(verb, "WIFI_CLEAR") == 0) return SP_CMD_WIFI_CLEAR;
    if (strcmp(verb, "REBOOT") == 0) return SP_CMD_REBOOT;
    if (strcmp(verb, "TOKEN_GET") == 0) return SP_CMD_TOKEN_GET;
    if (strcmp(verb, "TOKEN_SET") == 0) return SP_CMD_TOKEN_SET;
    if (strcmp(verb, "UPDATE_CHECK") == 0) return SP_CMD_UPDATE_CHECK;
    if (strcmp(verb, "UPDATE_NOW") == 0) return SP_CMD_UPDATE_NOW;
    if (strcmp(verb, "LIST_ROLLBACK") == 0) return SP_CMD_LIST_ROLLBACK;
    if (strcmp(verb, "AUTOUPD_GET") == 0) return SP_CMD_AUTOUPD_GET;
    if (strcmp(verb, "AUTOUPD_SET") == 0) return SP_CMD_AUTOUPD_SET;
    if (strcmp(verb, "HOSTNAME_GET") == 0) return SP_CMD_HOSTNAME_GET;
    if (strcmp(verb, "HOSTNAME_SET") == 0) return SP_CMD_HOSTNAME_SET;
    if (strcmp(verb, "DOH_GET") == 0) return SP_CMD_DOH_GET;
    if (strcmp(verb, "DOH_SET") == 0) return SP_CMD_DOH_SET;
    return SP_CMD_UNKNOWN;
}

int sp_valid_token(const char *s) {
    if (!s) return 0;
    size_t n = strlen(s);
    return (n >= 8 && n <= 64) ? 1 : 0;
}

static int is_space(char c) { return c == ' ' || c == '\t'; }

sp_result proto_parse(const char *line, size_t len, sp_line *out) {
    if (!out) return SP_ERR_EMPTY;
    memset(out, 0, sizeof(*out));
    if (!line) return SP_ERR_EMPTY;

    size_t i = 0;
    int tok = 0;

    while (i < len) {
        while (i < len && is_space(line[i])) i++;
        if (i >= len) break; /* trailing spaces */

        if (tok >= SP_MAX_TOKENS) return SP_ERR_TOO_MANY_TOKENS;

        char *dst = (tok == 0) ? out->verb : out->args[tok - 1];
        size_t cap = (tok == 0) ? sizeof(out->verb) : SP_MAX_TOKEN;
        size_t d = 0;

        if (line[i] == '"') {
            /* quoted token */
            i++;
            int closed = 0;
            while (i < len) {
                char c = line[i];
                if (c == '\\') {
                    if (i + 1 >= len) { memset(out, 0, sizeof(*out)); return SP_ERR_BAD_ESCAPE; }
                    char e = line[i + 1];
                    if (e != '"' && e != '\\') { memset(out, 0, sizeof(*out)); return SP_ERR_BAD_ESCAPE; }
                    c = e;
                    i += 2;
                } else if (c == '"') {
                    i++;
                    closed = 1;
                    break;
                } else {
                    i++;
                }
                if (d + 1 >= cap) { memset(out, 0, sizeof(*out)); return SP_ERR_TOKEN_TOO_LONG; }
                dst[d++] = c;
            }
            if (!closed) { memset(out, 0, sizeof(*out)); return SP_ERR_UNTERMINATED_QUOTE; }
            /* after closing quote, next char must be space or end */
            if (i < len && !is_space(line[i])) { memset(out, 0, sizeof(*out)); return SP_ERR_UNEXPECTED_QUOTE; }
        } else {
            /* bare token: no spaces, no quotes */
            while (i < len && !is_space(line[i])) {
                char c = line[i];
                if (c == '"') { memset(out, 0, sizeof(*out)); return SP_ERR_UNEXPECTED_QUOTE; }
                if (d + 1 >= cap) { memset(out, 0, sizeof(*out)); return SP_ERR_TOKEN_TOO_LONG; }
                dst[d++] = c;
                i++;
            }
        }
        dst[d] = '\0';
        tok++;
    }

    if (tok == 0) return SP_ERR_EMPTY;

    out->id = sp_lookup_verb(out->verb);
    out->argc = tok - 1;
    return SP_OK;
}

int sp_valid_ipv4(const char *s) {
    if (!s || !*s) return 0;
    int octets = 0;
    const char *p = s;
    while (*p && octets < 4) {
        if (*p < '0' || *p > '9') return 0; /* no sign/space */
        int val = 0, digits = 0;
        while (*p >= '0' && *p <= '9') {
            val = val * 10 + (*p - '0');
            digits++;
            if (digits > 3) return 0;
            if (val > 255) return 0;
            p++;
        }
        octets++;
        if (octets < 4) {
            if (*p != '.') return 0;
            p++;
            if (*p == '\0') return 0; /* trailing dot */
        }
    }
    if (*p != '\0') return 0;   /* extra chars, e.g. 1.2.3.4.5 */
    return octets == 4;
}

size_t proto_format_resp(char *buf, size_t cap, const char *prefix,
                         const char *const kv[][2], size_t n) {
    if (!buf || cap == 0) return 0;
    size_t o = 0;
    buf[0] = '\0';
#define PUT(s)                                                                 \
    do {                                                                       \
        size_t _l = strlen(s);                                                  \
        if (o + _l + 1 > cap) { buf[0] = '\0'; return 0; }                      \
        memcpy(buf + o, (s), _l);                                              \
        o += _l;                                                               \
        buf[o] = '\0';                                                         \
    } while (0)

    if (prefix) PUT(prefix);
    for (size_t k = 0; k < n; k++) {
        const char *key = kv[k][0];
        const char *val = kv[k][1] ? kv[k][1] : "";
        if (o > 0) PUT(" ");
        PUT(key);
        PUT("=");
        PUT(val);
    }
#undef PUT
    return o;
}

size_t sp_quote(char *out, size_t cap, const char *in) {
    if (!out || cap < 3) return 0;
    size_t o = 0;
    if (o + 1 >= cap) return 0;
    out[o++] = '"';
    for (const char *p = in; p && *p; p++) {
        char c = *p;
        if (c == '"' || c == '\\') {
            if (o + 2 >= cap) return 0;
            out[o++] = '\\';
            out[o++] = c;
        } else {
            if (o + 1 >= cap) return 0;
            out[o++] = c;
        }
    }
    if (o + 1 >= cap) return 0;
    out[o++] = '"';
    out[o] = '\0';
    return o;
}
