/* hostname.c - mDNS hostname validation + persistence abstraction (pure C). */
#include "hostname.h"

#include <stdio.h>
#include <string.h>

static hostname_store s_store;
static int s_have_store = 0;

static int is_alpha_num_dash(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '-';
}

int hostname_valid(const char *s) {
    if (!s) return 0;
    size_t n = strlen(s);
    if (n == 0 || n > HOSTNAME_MAX) return 0;
    if (s[0] == '-' || s[n - 1] == '-') return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!is_alpha_num_dash(c)) return 0;
    }
    return 1;
}

size_t hostname_normalize(const char *in, char *out, size_t cap) {
    if (!in || !out || cap == 0) return 0;
    size_t n = strlen(in);
    if (n == 0 || n > HOSTNAME_MAX || cap <= n) return 0;
    if (in[0] == '-' || in[n - 1] == '-') return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)in[i];
        if (!is_alpha_num_dash(c)) return 0;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
        out[i] = (char)c;
    }
    out[n] = '\0';
    return n;
}

void hostname_set_store(const hostname_store *st) {
    if (st && st->load && st->save) {
        s_store = *st;
        s_have_store = 1;
    } else {
        memset(&s_store, 0, sizeof(s_store));
        s_have_store = 0;
    }
}

void hostname_store_get(char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (s_have_store && s_store.load) {
        char raw[HOSTNAME_MAX + 2];
        memset(raw, 0, sizeof(raw));
        if (s_store.load(raw, sizeof(raw), s_store.ctx) &&
            hostname_valid(raw)) {
            if (hostname_normalize(raw, out, cap) > 0) return;
        }
    }
    snprintf(out, cap, "%s", HOSTNAME_DEFAULT);
}

int hostname_store_set(const char *label, char *norm, size_t normcap) {
    char local[HOSTNAME_MAX + 1];
    char *dst = norm ? norm : local;
    size_t cap = norm ? normcap : sizeof(local);
    size_t n = hostname_normalize(label, dst, cap);
    if (n == 0) return 0;
    if (!s_have_store || !s_store.save) return -1;
    if (!s_store.save(dst, s_store.ctx)) return -1;
    return 1;
}
