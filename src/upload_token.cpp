/* upload_token.cpp - NVS-backed per-device upload token (glue layer). */
#include "upload_token.h"

#include <Arduino.h>
#include <Preferences.h>
#include <esp_random.h>

#include "secrets.h"

#include <string.h>

static const char *NS = "cfg";
static const char *KEY = "token";
static bool s_printed_once = false;

/* Fallback if NVS has no token and none could be generated. */
#ifndef ESPHOLE_UPLOAD_TOKEN
#define ESPHOLE_UPLOAD_TOKEN "change-me-please"
#endif

static bool token_valid_len(size_t n) {
    return n >= UPLOAD_TOKEN_MIN && n <= UPLOAD_TOKEN_MAX;
}

/* Generate a 16-hex-char token from the hardware RNG. Writes NUL-terminated. */
static void generate_token(char *out, size_t cap) {
    static const char hex[] = "0123456789abcdef";
    uint32_t r[2] = {(uint32_t)esp_random(), (uint32_t)esp_random()};
    size_t o = 0;
    for (int i = 0; i < 2; i++) {
        for (int s = 28; s >= 0 && o + 2 < cap; s -= 4) {
            uint8_t nib = (uint8_t)((r[i] >> s) & 0xF);
            out[o++] = hex[nib];
        }
    }
    out[o] = '\0';
}

bool upload_token_get(char *out, size_t outcap) {
    if (!out || outcap == 0) return false;
    Preferences p;
    if (!p.begin(NS, true)) return false;
    String t = p.getString(KEY, "");
    p.end();
    if (t.length() == 0) return false;
    strncpy(out, t.c_str(), outcap - 1);
    out[outcap - 1] = '\0';
    return true;
}

bool upload_token_init(char *out, size_t outcap) {
    if (out && outcap) out[0] = '\0';

    Preferences p;
    if (p.begin(NS, false)) {
        String t = p.getString(KEY, "");
        if (t.length() >= UPLOAD_TOKEN_MIN && t.length() <= UPLOAD_TOKEN_MAX) {
            if (out && outcap) {
                strncpy(out, t.c_str(), outcap - 1);
                out[outcap - 1] = '\0';
            }
            p.end();
            return true;
        }
        /* First boot: generate a 16-hex token, store it, print it ONCE. */
        char gen[32];
        generate_token(gen, sizeof(gen));
        p.putString(KEY, gen);
        p.end();
        if (!s_printed_once) {
            s_printed_once = true;
            Serial.printf("[cfg] generated upload token: %s (POST /upload X-Blocklist-Token)\n", gen);
        }
        if (out && outcap) {
            strncpy(out, gen, outcap - 1);
            out[outcap - 1] = '\0';
        }
        return true;
    }

    /* NVS unavailable -> fallback to compile-time default. */
    if (out && outcap) {
        strncpy(out, ESPHOLE_UPLOAD_TOKEN, outcap - 1);
        out[outcap - 1] = '\0';
    }
    return false;
}

bool upload_token_set(const char *tok) {
    if (!tok) return false;
    size_t n = strlen(tok);
    if (!token_valid_len(n)) return false;
    Preferences p;
    if (!p.begin(NS, false)) return false;
    size_t w = p.putString(KEY, tok);
    p.end();
    return w > 0;
}

bool upload_token_matches(const char *candidate, size_t len) {
    if (!candidate) return false;
    char active[UPLOAD_TOKEN_MAX + 1];
    if (!upload_token_get(active, sizeof(active))) {
        /* NVS empty: last-resort fallback to the compile-time default. */
        strncpy(active, ESPHOLE_UPLOAD_TOKEN, sizeof(active) - 1);
        active[sizeof(active) - 1] = '\0';
    }
    size_t alen = strlen(active);
    if (alen != len) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < alen; i++) diff |= (unsigned char)(candidate[i] ^ active[i]);
    return diff == 0;
}
