/* update_verify.c - Pure C17 SHA-256 + manifest / self-test / rollback helpers. */
#include "update_verify.h"

#include <string.h>

/* ------------------------------------------------------------------------- */
/* SHA-256 (FIPS 180-4)                                                      */
/* ------------------------------------------------------------------------- */

static const uint32_t k_sha256[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
    0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
    0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
    0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
    0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
    0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
    0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
    0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static uint32_t rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

static void sha256_transform(au_sha256_ctx *ctx, const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) |
               (uint32_t)block[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^
                      (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^
                      (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2],
             d = ctx->state[3], e = ctx->state[4], f = ctx->state[5],
             g = ctx->state[6], h = ctx->state[7];

    for (int i = 0; i < 64; i++) {
        uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + s1 + ch + k_sha256[i] + w[i];
        uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

void au_sha256_init(au_sha256_ctx *ctx) {
    if (!ctx) return;
    ctx->state[0] = 0x6a09e667u;
    ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u;
    ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu;
    ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu;
    ctx->state[7] = 0x5be0cd19u;
    ctx->bitlen = 0;
    ctx->datalen = 0;
}

void au_sha256_update(au_sha256_ctx *ctx, const void *data, size_t len) {
    if (!ctx || (!data && len)) return;
    const uint8_t *p = (const uint8_t *)data;
    ctx->bitlen += (uint64_t)len * 8u;

    if (ctx->datalen) {
        size_t need = 64u - ctx->datalen;
        size_t take = (len < need) ? len : need;
        if (take) {
            memcpy(ctx->data + ctx->datalen, p, take);
            ctx->datalen += take;
            p += take;
            len -= take;
        }
        if (ctx->datalen == 64u) {
            sha256_transform(ctx, ctx->data);
            ctx->datalen = 0;
        }
    }
    while (len >= 64u) {
        sha256_transform(ctx, p);
        p += 64u;
        len -= 64u;
    }
    if (len) {
        memcpy(ctx->data, p, len);
        ctx->datalen = len;
    }
}

void au_sha256_final(au_sha256_ctx *ctx, uint8_t out[32]) {
    if (!ctx || !out) return;
    uint64_t bits = ctx->bitlen;
    size_t i = ctx->datalen;

    ctx->data[i++] = 0x80u;
    if (i > 56u) {
        while (i < 64u) ctx->data[i++] = 0;
        sha256_transform(ctx, ctx->data);
        i = 0;
    }
    while (i < 56u) ctx->data[i++] = 0;
    for (int j = 7; j >= 0; j--) {
        ctx->data[56 + (7 - j)] = (uint8_t)(bits >> (j * 8));
    }
    sha256_transform(ctx, ctx->data);

    for (int j = 0; j < 8; j++) {
        out[j * 4] = (uint8_t)(ctx->state[j] >> 24);
        out[j * 4 + 1] = (uint8_t)(ctx->state[j] >> 16);
        out[j * 4 + 2] = (uint8_t)(ctx->state[j] >> 8);
        out[j * 4 + 3] = (uint8_t)ctx->state[j];
    }
}

void au_sha256_hex(const uint8_t digest[32], char out[AU_SHA256_HEX_CAP]) {
    static const char hex[] = "0123456789abcdef";
    if (!out) return;
    if (!digest) {
        out[0] = '\0';
        return;
    }
    for (int i = 0; i < 32; i++) {
        out[i * 2] = hex[digest[i] >> 4];
        out[i * 2 + 1] = hex[digest[i] & 0x0Fu];
    }
    out[AU_SHA256_HEX_LEN] = '\0';
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int au_sha256_is_hex(const char *s) {
    if (!s) return 0;
    for (size_t i = 0; i < AU_SHA256_HEX_LEN; i++) {
        if (hex_nibble(s[i]) < 0) return 0;
    }
    return s[AU_SHA256_HEX_LEN] == '\0';
}

int au_sha256_hex_eq(const char *a, const char *b) {
    if (!au_sha256_is_hex(a) || !au_sha256_is_hex(b)) return 0;
    unsigned char diff = 0;
    for (size_t i = 0; i < AU_SHA256_HEX_LEN; i++) {
        int x = hex_nibble(a[i]);
        int y = hex_nibble(b[i]);
        diff |= (unsigned char)(x ^ y);
    }
    return diff == 0;
}

int au_sha256_parse_hex(const char *hex, uint8_t out[32]) {
    if (!out || !au_sha256_is_hex(hex)) return -1;
    for (size_t i = 0; i < 32; i++) {
        int hi = hex_nibble(hex[i * 2]);
        int lo = hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Minimal top-level JSON object scanner (list-manifest.json)                */
/* ------------------------------------------------------------------------- */

static const char *json_ws(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
        p++;
    return p;
}

static int json_string(const char **pp, const char *end, char *out,
                       size_t cap) {
    const char *p = json_ws(*pp, end);
    if (p >= end || *p != '"' || !out || cap == 0) return -1;
    p++;
    size_t o = 0;
    while (p < end) {
        unsigned char c = (unsigned char)*p++;
        if (c == '"') {
            out[o] = '\0';
            *pp = p;
            return 0;
        }
        if (c == '\\') {
            if (p >= end) return -1;
            char e = *p++;
            switch (e) {
            case '"': c = '"'; break;
            case '\\': c = '\\'; break;
            case '/': c = '/'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            default:
                /* Manifest fields never need \uXXXX; reject rather than guess. */
                return -1;
            }
        }
        if (c < 0x20u) return -1;
        if (o + 1 >= cap) return -1;
        out[o++] = (char)c;
    }
    return -1;
}

static int json_u32(const char **pp, const char *end, uint32_t *out) {
    const char *p = json_ws(*pp, end);
    if (p >= end || *p < '0' || *p > '9') return -1;
    uint64_t v = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        v = v * 10u + (uint64_t)(*p - '0');
        if (v > 0xFFFFFFFFull) return -1;
        p++;
    }
    *pp = p;
    if (out) *out = (uint32_t)v;
    return 0;
}

static int json_skip_string(const char **pp, const char *end) {
    const char *p = json_ws(*pp, end);
    if (p >= end || *p != '"') return -1;
    p++;
    while (p < end) {
        unsigned char c = (unsigned char)*p++;
        if (c == '"') {
            *pp = p;
            return 0;
        }
        if (c == '\\') {
            if (p >= end) return -1;
            char e = *p++;
            if (e != '"' && e != '\\' && e != '/' && e != 'b' && e != 'f' &&
                e != 'n' && e != 'r' && e != 't')
                return -1;
        } else if (c < 0x20u) {
            return -1;
        }
    }
    return -1;
}

/* Skip any JSON value (nested objects/arrays/strings) with a small depth cap. */
static int json_skip(const char **pp, const char *end, int depth) {
    if (depth > 16) return -1;
    const char *p = json_ws(*pp, end);
    if (p >= end) return -1;
    if (*p == '"') {
        return json_skip_string(&p, end) == 0 ? (*pp = p, 0) : -1;
    }
    if (*p == '{' || *p == '[') {
        char open = *p;
        char close = (open == '{') ? '}' : ']';
        p++;
        p = json_ws(p, end);
        if (p < end && *p == close) {
            *pp = p + 1;
            return 0;
        }
        for (;;) {
            if (open == '{') {
                if (json_skip_string(&p, end) != 0) return -1;
                p = json_ws(p, end);
                if (p >= end || *p != ':') return -1;
                p++;
            }
            if (json_skip(&p, end, depth + 1) != 0) return -1;
            p = json_ws(p, end);
            if (p >= end) return -1;
            if (*p == ',') {
                p++;
                continue;
            }
            if (*p == close) {
                *pp = p + 1;
                return 0;
            }
            return -1;
        }
    }
    if (p + 4 <= end && memcmp(p, "true", 4) == 0) {
        *pp = p + 4;
        return 0;
    }
    if (p + 5 <= end && memcmp(p, "false", 5) == 0) {
        *pp = p + 5;
        return 0;
    }
    if (p + 4 <= end && memcmp(p, "null", 4) == 0) {
        *pp = p + 4;
        return 0;
    }
    /* number */
    const char *start = p;
    if (p < end && *p == '-') p++;
    if (p >= end || *p < '0' || *p > '9') return -1;
    while (p < end && *p >= '0' && *p <= '9') p++;
    if (p < end && *p == '.') {
        p++;
        if (p >= end || *p < '0' || *p > '9') return -1;
        while (p < end && *p >= '0' && *p <= '9') p++;
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        p++;
        if (p < end && (*p == '+' || *p == '-')) p++;
        if (p >= end || *p < '0' || *p > '9') return -1;
        while (p < end && *p >= '0' && *p <= '9') p++;
    }
    if (p == start) return -1;
    *pp = p;
    return 0;
}

int au_parse_list_manifest(const char *json, size_t len, au_manifest *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    if (!json) return -1;

    const char *p = json;
    const char *end = json + len;
    p = json_ws(p, end);
    if (p >= end || *p != '{') return -1;
    p++;

    int got_tier = 0, got_count = 0, got_bytes = 0, got_sha = 0;
    int got_published = 0;

    p = json_ws(p, end);
    if (p < end && *p == '}') {
        p++;
    } else {
        for (;;) {
            char key[32];
            if (json_string(&p, end, key, sizeof(key)) != 0) return -1;
            p = json_ws(p, end);
            if (p >= end || *p != ':') return -1;
            p++;
            p = json_ws(p, end);

            if (strcmp(key, "tier") == 0) {
                if (json_string(&p, end, out->tier, sizeof(out->tier)) != 0)
                    return -1;
                got_tier = 1;
            } else if (strcmp(key, "count") == 0) {
                if (json_u32(&p, end, &out->count) != 0) return -1;
                got_count = 1;
            } else if (strcmp(key, "bytes") == 0) {
                if (json_u32(&p, end, &out->bytes) != 0) return -1;
                got_bytes = 1;
            } else if (strcmp(key, "sha256") == 0) {
                if (json_string(&p, end, out->sha256,
                                sizeof(out->sha256)) != 0)
                    return -1;
                got_sha = 1;
            } else if (strcmp(key, "published_at") == 0) {
                if (json_string(&p, end, out->published_at,
                                sizeof(out->published_at)) != 0)
                    return -1;
                got_published = 1;
            } else if (strcmp(key, "prev_sha256") == 0) {
                if (p + 4 <= end && memcmp(p, "null", 4) == 0) {
                    p += 4;
                    out->has_prev = 0;
                    out->prev_sha256[0] = '\0';
                } else {
                    if (json_string(&p, end, out->prev_sha256,
                                    sizeof(out->prev_sha256)) != 0)
                        return -1;
                    out->has_prev = 1;
                }
            } else {
                if (json_skip(&p, end, 0) != 0) return -1;
            }

            p = json_ws(p, end);
            if (p >= end) return -1;
            if (*p == ',') {
                p++;
                continue;
            }
            if (*p == '}') {
                p++;
                break;
            }
            return -1;
        }
    }

    p = json_ws(p, end);
    if (p != end) return -1;
    if (!got_tier || !got_count || !got_bytes || !got_sha) return -1;
    if (out->tier[0] == '\0') return -1;
    if (out->count == 0) return -1;
    if (!au_sha256_is_hex(out->sha256)) return -1;
    uint64_t expect = 16u + (uint64_t)out->count * 8u;
    if (expect > 0xFFFFFFFFull || out->bytes != (uint32_t)expect) return -1;
    if (out->has_prev && !au_sha256_is_hex(out->prev_sha256)) return -1;
    if (!got_published) out->published_at[0] = '\0';

    out->valid = 1;
    return 0;
}

au_update_decision au_decide_update(const au_manifest *m,
                                    const char *installed_sha) {
    if (!m || !m->valid) return AU_DECISION_BAD_MANIFEST;
    if (!installed_sha || installed_sha[0] == '\0') return AU_DECISION_INSTALL;
    if (au_sha256_hex_eq(installed_sha, m->sha256))
        return AU_DECISION_UP_TO_DATE;
    return AU_DECISION_INSTALL;
}

au_verify_result au_verify_artifact(uint32_t expected_bytes,
                                    const char *expected_sha,
                                    uint32_t got_bytes,
                                    const char *got_sha) {
    if (!expected_sha || !got_sha || !au_sha256_is_hex(expected_sha) ||
        !au_sha256_is_hex(got_sha))
        return AU_VERIFY_BAD_ARG;
    if (expected_bytes != 0 && expected_bytes != got_bytes)
        return AU_VERIFY_SIZE;
    if (!au_sha256_hex_eq(expected_sha, got_sha)) return AU_VERIFY_SHA;
    return AU_VERIFY_OK;
}

int au_self_test(const char *const *names, size_t count, au_lookup_fn lookup,
                 void *ctx, size_t *out_hit) {
    if (out_hit) *out_hit = 0;
    if (!names || !lookup) return -1;
    for (size_t i = 0; i < count; i++) {
        if (!names[i]) return -1;
        if (lookup(names[i], ctx) != 0) {
            if (out_hit) *out_hit = i;
            return 1;
        }
    }
    return 0;
}

au_rollback_status au_rollback_select(const au_manifest *m,
                                      const char *installed_sha,
                                      char out_sha[AU_SHA256_HEX_CAP]) {
    if (out_sha) out_sha[0] = '\0';
    if (!m || !m->valid || !m->has_prev ||
        !au_sha256_is_hex(m->prev_sha256))
        return AU_ROLLBACK_NONE;
    /* A manifest whose prev equals current is not a usable rollback. */
    if (au_sha256_hex_eq(m->prev_sha256, m->sha256))
        return AU_ROLLBACK_NONE;
    if (installed_sha && installed_sha[0] &&
        au_sha256_hex_eq(installed_sha, m->prev_sha256))
        return AU_ROLLBACK_ALREADY;
    if (out_sha) {
        memcpy(out_sha, m->prev_sha256, AU_SHA256_HEX_CAP);
    }
    return AU_ROLLBACK_AVAILABLE;
}
