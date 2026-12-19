/*
 * auto_update.cpp - M9b board-side HTTPS blocklist auto-update glue.
 *
 * Low-priority task: waits boot delay / interval, or a serial-requested
 * UPDATE_CHECK / UPDATE_NOW / LIST_ROLLBACK. Every fetch is strict HTTPS using
 * the built-in ESP CA bundle with full certificate validation (no setInsecure,
 * no redirect following). Candidate installs reuse blocklist_install_stream()
 * (4 KB scratch, header-first validation). After install the embedded
 * must-resolve names are looked up; on any hit (or SHA mismatch) the bad table
 * is invalidated and the published blocklist.prev.bin is restored, or the
 * table stays invalidated (embedded fallback) if rollback is unavailable.
 */
#include "auto_update.h"

#include <Arduino.h>
#include <stdio.h>
#include <string.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp32-hal-psram.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <time.h>

#include "blocklist_store.h"
#include "flash_upload.h"
#include "must_resolve.h"
#include "serial_cmd.h"
#include "update_verify.h"

#define AU_NVS_NS "cfg"
#define AU_NVS_KEY_ENABLED "autoupd_enabled"
#define AU_NVS_KEY_INTERVAL "au_interval_h"
#define AU_NVS_KEY_URL "autoupd_url"
#define AU_NVS_KEY_INSTALLED_SHA "installed_sha"
#define AU_NVS_KEY_LAST_CHECK "last_check_at"
#define AU_NVS_KEY_LAST_RESULT "last_result"

#define AU_TIER_NAME "standard"
#define AU_TASK_STACK 12288u
#define AU_TASK_PRIO 1u

#define AU_HTTP_CONNECT_TIMEOUT_MS 10000
#define AU_HTTP_READ_TIMEOUT_MS 15000
#define AU_TLS_HANDSHAKE_TIMEOUT_S 15u
#define AU_NTP_MIN_EPOCH 1700000000u /* 2023-11; rejects 1970 pre-SNTP clock */
#define AU_NTP_WAIT_MS 10000u

typedef enum {
    AU_REQ_NONE = 0,
    AU_REQ_CHECK = 1,
    AU_REQ_UPDATE = 2,
    AU_REQ_ROLLBACK = 3,
    AU_REQ_AUTO = 4,
} au_req_t;

typedef enum {
    INS_OK = 0,
    INS_HEAP = -1,
    INS_DOWNLOAD = -2,
    INS_VERIFY = -3,
} ins_result;

typedef struct {
    char result[AU_RESULT_STR_MAX];
    bool check_ok;
    uint32_t check_at;
} au_outcome;

typedef struct {
    NetworkClient *stream;
    au_sha256_ctx sha;
    uint32_t got;
    uint32_t total;
    bool heap_low;
    int read_err;
} artifact_stream_ctx;

static SemaphoreHandle_t s_mu = NULL;
static TaskHandle_t s_task = NULL;
static auto_update_info s_info = {false, AU_INTERVAL_DEFAULT_H, "", 0, "never",
                                  false};
static char s_base_url[192] = AU_BASE_URL_DEFAULT;
static au_req_t s_req = AU_REQ_NONE;
static uint64_t s_next_auto_ms = 0;
static uint8_t s_scratch[FU_STREAM_CHUNK];

static void ensure_mu(void) {
    if (!s_mu) {
        s_mu = xSemaphoreCreateMutex();
    }
}

static uint64_t now_ms64(void) {
    return (uint64_t)(esp_timer_get_time() / 1000ULL);
}

static bool valid_result_token(const char *s) {
    if (!s || !*s) return false;
    size_t n = 0;
    for (; s[n]; n++) {
        if (n + 1 >= AU_RESULT_STR_MAX) return false;
        char c = s[n];
        if (!((c >= 'a' && c <= 'z') || c == '_')) return false;
    }
    return true;
}

static void out_set(au_outcome *o, const char *token) {
    if (!o) return;
    snprintf(o->result, sizeof(o->result), "%s", token);
}

static bool url_is_https(const char *url) {
    if (!url) return false;
    if (strncmp(url, "https://", 8) != 0) return false;
    if (url[8] == '\0') return false;
    for (const char *p = url; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c <= 0x20u || c == 0x7fu || c == '"' || c == '\\') return false;
    }
    return true;
}

static bool normalize_base_url(const char *in, char *out, size_t cap) {
    if (!in || !out || cap == 0 || !url_is_https(in)) return false;
    size_t n = strlen(in);
    while (n > 8u && in[n - 1u] == '/') n--;
    if (n <= 8u || n >= cap) return false;
    memcpy(out, in, n);
    out[n] = '\0';
    return url_is_https(out);
}

static bool build_list_url(char *out, size_t cap, const char *base,
                           const char *suffix) {
    if (!out || cap == 0 || !base || !suffix) return false;
    int n = snprintf(out, cap, "%s/%s/%s", base, AU_TIER_NAME, suffix);
    if (n <= 0 || (size_t)n >= cap) return false;
    return url_is_https(out);
}

/* ---- state / NVS helpers ---- */

static void state_set_installed_sha(const char *sha) {
    char norm[AU_SHA_HEX_MAX];
    if (sha && au_sha256_is_hex(sha)) {
        snprintf(norm, sizeof(norm), "%s", sha);
    } else {
        norm[0] = '\0';
    }

    ensure_mu();
    xSemaphoreTake(s_mu, portMAX_DELAY);
    bool changed = strcmp(s_info.installed_sha, norm) != 0;
    if (changed) {
        snprintf(s_info.installed_sha, sizeof(s_info.installed_sha), "%s",
                 norm);
    }
    bool ok = false;
    Preferences p;
    if (p.begin(AU_NVS_NS, false)) {
        if (norm[0]) {
            ok = p.putString(AU_NVS_KEY_INSTALLED_SHA, norm) > 0;
        } else {
            ok = p.remove(AU_NVS_KEY_INSTALLED_SHA);
        }
        p.end();
    }
    xSemaphoreGive(s_mu);
    if (!ok) {
        Serial.println("[autoupd] NVS installed_sha write failed");
    } else if (changed) {
        Serial.printf("[autoupd] installed_sha -> %.16s\n",
                      norm[0] ? norm : "none");
    }
}

static void load_config(void) {
    bool default_enabled = psramFound();
    s_info.enabled = default_enabled;
    s_info.interval_h = AU_INTERVAL_DEFAULT_H;
    s_info.installed_sha[0] = '\0';
    s_info.last_check_at = 0;
    snprintf(s_info.last_result, sizeof(s_info.last_result), "never");
    snprintf(s_base_url, sizeof(s_base_url), "%s", AU_BASE_URL_DEFAULT);

    bool need_enabled = true, need_interval = true, need_url = true;
    bool installed_invalid = false;

    Preferences p;
    if (p.begin(AU_NVS_NS, true)) {
        if (p.isKey(AU_NVS_KEY_ENABLED)) {
            s_info.enabled = p.getBool(AU_NVS_KEY_ENABLED, default_enabled);
            need_enabled = false;
        }
        if (p.isKey(AU_NVS_KEY_INTERVAL)) {
            uint32_t iv = p.getUInt(AU_NVS_KEY_INTERVAL,
                                    AU_INTERVAL_DEFAULT_H);
            if (iv >= AU_INTERVAL_MIN_H && iv <= AU_INTERVAL_MAX_H) {
                s_info.interval_h = iv;
                need_interval = false;
            } else {
                Serial.printf(
                    "[autoupd] invalid au_interval_h=%u; reset to %u\n",
                    (unsigned)iv, (unsigned)AU_INTERVAL_DEFAULT_H);
            }
        }
        if (p.isKey(AU_NVS_KEY_URL)) {
            String u = p.getString(AU_NVS_KEY_URL, "");
            char norm[sizeof(s_base_url)];
            if (normalize_base_url(u.c_str(), norm, sizeof(norm))) {
                snprintf(s_base_url, sizeof(s_base_url), "%s", norm);
                need_url = false;
            } else {
                Serial.println(
                    "[autoupd] invalid autoupd_url in NVS (requires https://); "
                    "resetting to default");
            }
        }
        if (p.isKey(AU_NVS_KEY_INSTALLED_SHA)) {
            String sha = p.getString(AU_NVS_KEY_INSTALLED_SHA, "");
            if (au_sha256_is_hex(sha.c_str())) {
                snprintf(s_info.installed_sha, sizeof(s_info.installed_sha),
                         "%s", sha.c_str());
            } else {
                installed_invalid = true;
            }
        }
        if (p.isKey(AU_NVS_KEY_LAST_CHECK)) {
            s_info.last_check_at = p.getUInt(AU_NVS_KEY_LAST_CHECK, 0);
        }
        if (p.isKey(AU_NVS_KEY_LAST_RESULT)) {
            String lr = p.getString(AU_NVS_KEY_LAST_RESULT, "");
            if (valid_result_token(lr.c_str())) {
                snprintf(s_info.last_result, sizeof(s_info.last_result), "%s",
                         lr.c_str());
            } else {
                snprintf(s_info.last_result, sizeof(s_info.last_result),
                         "never");
            }
        }
        p.end();
    } else {
        Serial.println("[autoupd] NVS cfg unavailable; using defaults");
    }

    if (need_enabled || need_interval || need_url) {
        Preferences w;
        if (w.begin(AU_NVS_NS, false)) {
            bool ok = true;
            if (need_enabled &&
                w.putBool(AU_NVS_KEY_ENABLED, s_info.enabled) == 0)
                ok = false;
            if (need_interval &&
                w.putUInt(AU_NVS_KEY_INTERVAL, s_info.interval_h) == 0)
                ok = false;
            if (need_url &&
                w.putString(AU_NVS_KEY_URL, s_base_url) == 0)
                ok = false;
            w.end();
            if (!ok) {
                Serial.println("[autoupd] failed to persist NVS defaults");
            }
        }
    }

    /* Sync installed_sha against the actually mapped ESPH partition. */
    char flash_sha[AU_SHA_HEX_MAX];
    if (blocklist_store_hash_installed(flash_sha) != 0) {
        flash_sha[0] = '\0';
    }
    if (installed_invalid || strcmp(flash_sha, s_info.installed_sha) != 0) {
        Serial.printf("[autoupd] installed_sha sync: NVS=%.16s flash=%.16s\n",
                      s_info.installed_sha[0] ? s_info.installed_sha : "none",
                      flash_sha[0] ? flash_sha : "none");
        state_set_installed_sha(flash_sha);
    }
}

void auto_update_get_info(auto_update_info *out) {
    if (!out) return;
    ensure_mu();
    xSemaphoreTake(s_mu, portMAX_DELAY);
    *out = s_info;
    xSemaphoreGive(s_mu);
}

bool auto_update_set(bool enabled, uint32_t interval_h) {
    if (interval_h < AU_INTERVAL_MIN_H || interval_h > AU_INTERVAL_MAX_H)
        return false;
    ensure_mu();
    xSemaphoreTake(s_mu, portMAX_DELAY);
    Preferences p;
    bool ok = false;
    if (p.begin(AU_NVS_NS, false)) {
        size_t w1 = p.putBool(AU_NVS_KEY_ENABLED, enabled);
        size_t w2 = p.putUInt(AU_NVS_KEY_INTERVAL, interval_h);
        p.end();
        ok = (w1 > 0 && w2 > 0);
    }
    if (ok) {
        s_info.enabled = enabled;
        s_info.interval_h = interval_h;
    }
    xSemaphoreGive(s_mu);
    if (ok) {
        Serial.printf("[autoupd] config saved: enabled=%u interval_h=%u\n",
                      (unsigned)(enabled ? 1 : 0), (unsigned)interval_h);
        if (s_task) xTaskNotifyGive(s_task);
    }
    return ok;
}

void auto_update_note_installed_sha(const char *sha) {
    state_set_installed_sha(sha);
}

void auto_update_note_flash_changed(void) {
    char sha[AU_SHA_HEX_MAX];
    if (blocklist_store_hash_installed(sha) != 0) sha[0] = '\0';
    state_set_installed_sha(sha);
}

/* ---- strict HTTPS fetch/install ---- */

static bool wait_for_time_valid(void) {
    if ((uint32_t)time(NULL) >= AU_NTP_MIN_EPOCH) return true;
    uint32_t start = millis();
    while ((uint32_t)(millis() - start) < AU_NTP_WAIT_MS) {
        delay(250);
        if ((uint32_t)time(NULL) >= AU_NTP_MIN_EPOCH) return true;
    }
    return false;
}

/* Fetch + parse <base>/standard/list-manifest.json. Returns 0 on success,
 * -1 on fetch/parse failure, -2 on low heap, -3 on bad manifest/tier/size. */
static int fetch_manifest(const char *base, au_manifest *out) {
    memset(out, 0, sizeof(*out));
    char url[256];
    if (!build_list_url(url, sizeof(url), base, "list-manifest.json")) {
        Serial.println("[autoupd] manifest URL invalid");
        return -1;
    }
    if (ESP.getFreeHeap() < AU_MIN_FREE_HEAP_BYTES) return -2;

    NetworkClientSecure tls;
    tls.useBuiltinCACertBundle();
    tls.setHandshakeTimeout(AU_TLS_HANDSHAKE_TIMEOUT_S);
    HTTPClient http;
    http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    http.setConnectTimeout(AU_HTTP_CONNECT_TIMEOUT_MS);
    http.setTimeout(AU_HTTP_READ_TIMEOUT_MS);
    if (!http.begin(tls, String(url))) {
        Serial.println("[autoupd] manifest HTTPS begin failed");
        return -1;
    }
    int status = http.GET();
    if (status != HTTP_CODE_OK) {
        Serial.printf("[autoupd] manifest GET failed: %d (%s)\n", status,
                      url);
        http.end();
        return -1;
    }
    int sz = http.getSize();
    if (sz <= 0 || (size_t)sz >= sizeof(s_scratch)) {
        Serial.printf("[autoupd] manifest bad Content-Length: %d\n", sz);
        http.end();
        return -3;
    }
    NetworkClient *stream = http.getStreamPtr();
    if (!stream) {
        Serial.println("[autoupd] manifest stream unavailable");
        http.end();
        return -1;
    }

    size_t got = 0;
    uint32_t start = millis();
    bool err = false, heap_low = false;
    while (got < (size_t)sz) {
        if (ESP.getFreeHeap() < AU_MIN_FREE_HEAP_BYTES) {
            heap_low = true;
            break;
        }
        int avail = stream->available();
        if (avail > 0) {
            size_t want = (size_t)sz - got;
            if (want > (size_t)avail) want = (size_t)avail;
            int n = stream->read(s_scratch + got, want);
            if (n > 0) {
                got += (size_t)n;
                continue;
            }
            if (n < 0 || (n == 0 && !stream->connected())) {
                err = true;
                break;
            }
        } else if (!stream->connected()) {
            err = true;
            break;
        }
        if ((uint32_t)(millis() - start) >= AU_HTTP_READ_TIMEOUT_MS) {
            err = true;
            break;
        }
        delay(10);
    }
    http.end();
    if (heap_low) return -2;
    if (err || got != (size_t)sz) {
        Serial.printf("[autoupd] manifest read failed: got=%u want=%d\n",
                      (unsigned)got, sz);
        return -1;
    }
    s_scratch[got] = '\0';
    if (au_parse_list_manifest((const char *)s_scratch, got, out) != 0) {
        Serial.println("[autoupd] bad manifest JSON/schema");
        return -3;
    }
    if (strcmp(out->tier, AU_TIER_NAME) != 0) {
        Serial.printf("[autoupd] manifest tier mismatch: got=%s want=%s\n",
                      out->tier, AU_TIER_NAME);
        return -3;
    }
    uint32_t cap = blocklist_store_capacity();
    if (cap == 0 || out->bytes > cap) {
        Serial.printf("[autoupd] manifest bytes=%u exceeds capacity=%u\n",
                      (unsigned)out->bytes, (unsigned)cap);
        return -3;
    }
    Serial.printf(
        "[autoupd] manifest ok: tier=%s count=%u bytes=%u sha=%.16s\n",
        out->tier, (unsigned)out->count, (unsigned)out->bytes,
        out->sha256);
    return 0;
}

static int artifact_read_cb(uint8_t *buf, size_t cap, void *vctx) {
    artifact_stream_ctx *c = (artifact_stream_ctx *)vctx;
    if (!c || !c->stream || !buf || cap == 0) return -1;
    if (c->got >= c->total) return 0;

    uint32_t start = millis();
    for (;;) {
        if (ESP.getFreeHeap() < AU_MIN_FREE_HEAP_BYTES) {
            c->heap_low = true;
            c->read_err = -2;
            return -1;
        }
        int avail = c->stream->available();
        if (avail > 0) {
            size_t want = cap;
            if (want > (size_t)avail) want = (size_t)avail;
            uint32_t left = c->total - c->got;
            if (want > (size_t)left) want = (size_t)left;
            int n = c->stream->read(buf, want);
            if (n > 0) {
                c->got += (uint32_t)n;
                au_sha256_update(&c->sha, buf, (size_t)n);
                return n;
            }
            if (n < 0) {
                c->read_err = -1;
                return -1;
            }
            if (!c->stream->connected()) return 0;
        } else if (!c->stream->connected()) {
            return 0;
        }
        if ((uint32_t)(millis() - start) >= AU_HTTP_READ_TIMEOUT_MS) {
            c->read_err = -3;
            return -1;
        }
        delay(10);
    }
}

static bool installer_touched_flash(int rc,
                                    const blocklist_install_result *res) {
    switch (rc) {
    case BLI_ERR_READ:
    case BLI_ERR_WRITE:
    case BLI_ERR_FINISH:
        return true;
    case BLI_ERR_BEGIN:
        return (res && res->begin_result == -5);
    default:
        return false;
    }
}

/*
 * GET an HTTPS artifact and stream it through the shared installer.
 * expected_bytes==0 uses HTTP Content-Length (prev artifact); expected_sha is
 * always required. State/NVS installed_sha is updated on success, and any
 * unverified table is invalidated before returning INS_VERIFY.
 */
static ins_result install_art(const char *url, uint32_t expected_bytes,
                              const char *expected_sha,
                              uint32_t *out_count) {
    if (out_count) *out_count = 0;
    if (!url_is_https(url)) {
        Serial.println("[autoupd] artifact URL rejected (not https)");
        return INS_DOWNLOAD;
    }
    if (!expected_sha || !au_sha256_is_hex(expected_sha)) {
        Serial.println("[autoupd] artifact expected sha invalid");
        return INS_DOWNLOAD;
    }
    if (ESP.getFreeHeap() < AU_MIN_FREE_HEAP_BYTES) return INS_HEAP;

    NetworkClientSecure tls;
    tls.useBuiltinCACertBundle();
    tls.setHandshakeTimeout(AU_TLS_HANDSHAKE_TIMEOUT_S);
    HTTPClient http;
    http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    http.setConnectTimeout(AU_HTTP_CONNECT_TIMEOUT_MS);
    http.setTimeout(AU_HTTP_READ_TIMEOUT_MS);
    if (!http.begin(tls, String(url))) {
        Serial.println("[autoupd] artifact HTTPS begin failed");
        return INS_DOWNLOAD;
    }
    int status = http.GET();
    if (status != HTTP_CODE_OK) {
        Serial.printf("[autoupd] artifact GET failed: %d\n", status);
        http.end();
        return INS_DOWNLOAD;
    }
    int cl = http.getSize();
    if (cl <= 0) {
        Serial.println("[autoupd] artifact missing Content-Length");
        http.end();
        return INS_DOWNLOAD;
    }
    uint32_t content_len = (uint32_t)cl;
    uint32_t cap = blocklist_store_capacity();
    if (content_len < FU_HEADER_SIZE || cap == 0 || content_len > cap) {
        Serial.printf("[autoupd] artifact size %u invalid for capacity %u\n",
                      (unsigned)content_len, (unsigned)cap);
        http.end();
        return INS_DOWNLOAD;
    }
    if (expected_bytes != 0 && content_len != expected_bytes) {
        Serial.printf(
            "[autoupd] artifact size mismatch: manifest=%u HTTP=%u\n",
            (unsigned)expected_bytes, (unsigned)content_len);
        http.end();
        return INS_DOWNLOAD;
    }
    NetworkClient *stream = http.getStreamPtr();
    if (!stream) {
        Serial.println("[autoupd] artifact stream unavailable");
        http.end();
        return INS_DOWNLOAD;
    }

    artifact_stream_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.stream = stream;
    ctx.total = content_len;
    au_sha256_init(&ctx.sha);

    blocklist_install_result res;
    memset(&res, 0, sizeof(res));
    int rc = blocklist_install_stream(artifact_read_cb, &ctx, content_len,
                                      s_scratch, sizeof(s_scratch), &res);
    http.end();

    if (rc != BLI_OK) {
        bool touched = installer_touched_flash(rc, &res);
        if (touched) auto_update_note_flash_changed();
        if (ctx.heap_low) {
            Serial.printf("[autoupd] download aborted: free heap below %u\n",
                          (unsigned)AU_MIN_FREE_HEAP_BYTES);
            return INS_HEAP;
        }
        Serial.printf(
            "[autoupd] install failed: rc=%d hdr=%d begin=%d finish=%d "
            "read_err=%d touched=%d\n",
            rc, res.header_result, res.begin_result, res.finish_result,
            ctx.read_err, (int)touched);
        return INS_DOWNLOAD;
    }
    if (ctx.got != content_len) {
        Serial.printf("[autoupd] stream byte count mismatch: got=%u want=%u\n",
                      (unsigned)ctx.got, (unsigned)content_len);
        auto_update_note_flash_changed();
        return INS_DOWNLOAD;
    }

    uint8_t digest[32];
    char got_sha[AU_SHA_HEX_MAX];
    au_sha256_final(&ctx.sha, digest);
    au_sha256_hex(digest, got_sha);

    au_verify_result vr =
        au_verify_artifact(expected_bytes, expected_sha, content_len, got_sha);
    if (vr != AU_VERIFY_OK) {
        Serial.printf("[autoupd] verify failed: expected=%.16s got=%.16s "
                      "(detail=%d)\n",
                      expected_sha, got_sha, (int)vr);
        /* Never serve a table that failed SHA verification. */
        blocklist_store_invalidate();
        state_set_installed_sha("");
        Serial.println("[autoupd] unverified table invalidated");
        return INS_VERIFY;
    }

    state_set_installed_sha(got_sha);
    if (out_count) *out_count = res.count;
    Serial.printf("[autoupd] streamed install OK: %u domains sha=%.16s\n",
                  (unsigned)res.count, got_sha);
    return INS_OK;
}

static int must_lookup_cb(const char *name, void *ctx) {
    (void)ctx;
    return blocklist_store_lookup_suffix(name) ? 1 : 0;
}

typedef enum {
    RB_NONE = 0,
    RB_OK = 1,
    RB_FAIL = 2,
} rb_status;

static rb_status try_rollback_prev(const char *base, const au_manifest *m,
                                   const char *phase, uint32_t *out_count) {
    if (!m->has_prev || !au_sha256_is_hex(m->prev_sha256) ||
        au_sha256_hex_eq(m->prev_sha256, m->sha256)) {
        Serial.printf("[autoupd] %s: rollback unavailable (no prev)\n",
                      phase);
        return RB_NONE;
    }
    if (WiFi.status() != WL_CONNECTED) {
        Serial.printf("[autoupd] %s: rollback failed (wifi down)\n", phase);
        return RB_FAIL;
    }
    if (ESP.getFreeHeap() < AU_MIN_FREE_HEAP_BYTES) {
        Serial.printf("[autoupd] %s: rollback failed (heap low)\n", phase);
        return RB_FAIL;
    }
    char url[256];
    if (!build_list_url(url, sizeof(url), base, "blocklist.prev.bin")) {
        Serial.printf("[autoupd] %s: rollback failed (url)\n", phase);
        return RB_FAIL;
    }
    Serial.printf("[autoupd] %s: rolling back to prev sha=%.16s\n", phase,
                  m->prev_sha256);
    uint32_t count = 0;
    ins_result ir = install_art(url, 0, m->prev_sha256, &count);
    if (ir == INS_OK) {
        Serial.printf("[autoupd] rolled back: %u domains sha=%.16s\n",
                      (unsigned)count, m->prev_sha256);
        if (out_count) *out_count = count;
        return RB_OK;
    }
    Serial.printf("[autoupd] %s: rollback failed (err=%d)\n", phase,
                  (int)ir);
    return RB_FAIL;
}

/* ---- operations ---- */

static void op_check(const char *base, au_outcome *out) {
    if (WiFi.status() != WL_CONNECTED) {
        out_set(out, "no_wifi");
        return;
    }
    if (ESP.getFreeHeap() < AU_MIN_FREE_HEAP_BYTES) {
        out_set(out, "heap_low");
        return;
    }
    if (!wait_for_time_valid()) {
        Serial.println("[autoupd] SNTP time not ready");
        out_set(out, "check_failed");
        return;
    }
    au_manifest m;
    int fr = fetch_manifest(base, &m);
    if (fr == -2) {
        out_set(out, "heap_low");
        return;
    }
    if (fr == -3) {
        out_set(out, "bad_manifest");
        return;
    }
    if (fr != 0) {
        out_set(out, "check_failed");
        return;
    }
    out->check_ok = true;
    out->check_at = (uint32_t)time(NULL);

    auto_update_info info;
    auto_update_get_info(&info);
    au_update_decision d = au_decide_update(&m, info.installed_sha);
    if (d == AU_DECISION_BAD_MANIFEST) {
        out_set(out, "bad_manifest");
    } else if (d == AU_DECISION_UP_TO_DATE) {
        out_set(out, "up_to_date");
    } else {
        out_set(out, "available");
    }
}

static void op_update(const char *base, au_outcome *out) {
    if (WiFi.status() != WL_CONNECTED) {
        out_set(out, "no_wifi");
        return;
    }
    if (ESP.getFreeHeap() < AU_MIN_FREE_HEAP_BYTES) {
        out_set(out, "heap_low");
        return;
    }
    if (!wait_for_time_valid()) {
        Serial.println("[autoupd] SNTP time not ready");
        out_set(out, "check_failed");
        return;
    }
    au_manifest m;
    int fr = fetch_manifest(base, &m);
    if (fr == -2) {
        out_set(out, "heap_low");
        return;
    }
    if (fr == -3) {
        out_set(out, "bad_manifest");
        return;
    }
    if (fr != 0) {
        out_set(out, "check_failed");
        return;
    }
    out->check_ok = true;
    out->check_at = (uint32_t)time(NULL);

    auto_update_info info;
    auto_update_get_info(&info);
    au_update_decision d = au_decide_update(&m, info.installed_sha);
    if (d == AU_DECISION_BAD_MANIFEST) {
        out_set(out, "bad_manifest");
        return;
    }
    if (d == AU_DECISION_UP_TO_DATE) {
        out_set(out, "up_to_date");
        return;
    }

    char url[256];
    if (!build_list_url(url, sizeof(url), base, "blocklist.bin")) {
        out_set(out, "download_failed");
        return;
    }
    Serial.printf("[autoupd] downloading candidate: count=%u bytes=%u "
                  "sha=%.16s\n",
                  (unsigned)m.count, (unsigned)m.bytes, m.sha256);
    uint32_t count = 0;
    ins_result ir = install_art(url, m.bytes, m.sha256, &count);
    if (ir == INS_HEAP) {
        out_set(out, "heap_low");
        return;
    }
    if (ir == INS_DOWNLOAD) {
        out_set(out, "download_failed");
        return;
    }
    if (ir == INS_VERIFY) {
        rb_status rb = try_rollback_prev(base, &m, "verify", NULL);
        if (rb == RB_OK)
            out_set(out, "rolled_back");
        else if (rb == RB_NONE)
            out_set(out, "verify_failed");
        else
            out_set(out, "rollback_failed");
        return;
    }

    /* Candidate installed; run the embedded must-resolve self-test. */
    size_t hit = 0;
    int st = au_self_test(must_resolve_domains, must_resolve_count,
                          must_lookup_cb, NULL, &hit);
    if (st == 0) {
        Serial.printf("[autoupd] self-test passed (%u domains)\n",
                      (unsigned)must_resolve_count);
        out_set(out, "updated");
        return;
    }

    const char *blocked =
        (st == 1 && hit < must_resolve_count) ? must_resolve_domains[hit]
                                              : "(unknown)";
    Serial.printf("[autoupd] self-test failed: %s blocked\n", blocked);
    /* Never serve a list that breaks must-resolve names while rolling back. */
    blocklist_store_invalidate();
    state_set_installed_sha("");
    Serial.println("[autoupd] self-test failed: candidate invalidated");

    rb_status rb = try_rollback_prev(base, &m, "selftest", &count);
    if (rb == RB_OK) {
        out_set(out, "rolled_back");
    } else if (rb == RB_NONE) {
        out_set(out, "selftest_failed");
    } else {
        out_set(out, "rollback_failed");
    }
}

static void op_rollback(const char *base, au_outcome *out) {
    if (WiFi.status() != WL_CONNECTED) {
        out_set(out, "no_wifi");
        return;
    }
    if (ESP.getFreeHeap() < AU_MIN_FREE_HEAP_BYTES) {
        out_set(out, "heap_low");
        return;
    }
    if (!wait_for_time_valid()) {
        Serial.println("[autoupd] SNTP time not ready");
        out_set(out, "check_failed");
        return;
    }
    au_manifest m;
    int fr = fetch_manifest(base, &m);
    if (fr == -2) {
        out_set(out, "heap_low");
        return;
    }
    if (fr == -3) {
        out_set(out, "bad_manifest");
        return;
    }
    if (fr != 0) {
        out_set(out, "check_failed");
        return;
    }
    out->check_ok = true;
    out->check_at = (uint32_t)time(NULL);

    auto_update_info info;
    auto_update_get_info(&info);
    char target[AU_SHA256_HEX_CAP];
    au_rollback_status rs =
        au_rollback_select(&m, info.installed_sha, target);
    if (rs == AU_ROLLBACK_NONE) {
        Serial.println("[autoupd] rollback unavailable (no prev in manifest)");
        out_set(out, "rollback_failed");
        return;
    }
    if (rs == AU_ROLLBACK_ALREADY) {
        Serial.println("[autoupd] already on prev artifact");
        out_set(out, "already_prev");
        return;
    }
    char url[256];
    if (!build_list_url(url, sizeof(url), base, "blocklist.prev.bin")) {
        out_set(out, "rollback_failed");
        return;
    }
    Serial.printf("[autoupd] rolling back (manual) to prev sha=%.16s\n",
                  target);
    uint32_t count = 0;
    ins_result ir = install_art(url, 0, target, &count);
    if (ir == INS_OK) {
        Serial.printf("[autoupd] rolled back (manual): %u domains sha=%.16s\n",
                      (unsigned)count, target);
        out_set(out, "rollback_ok");
    } else if (ir == INS_HEAP) {
        out_set(out, "heap_low");
    } else {
        Serial.printf("[autoupd] manual rollback failed: err=%d\n", (int)ir);
        out_set(out, "rollback_failed");
    }
}

static void commit_outcome(const au_outcome *out, char *result_out,
                           size_t result_cap, char *sha_out, size_t sha_cap,
                           uint32_t *check_at_out) {
    xSemaphoreTake(s_mu, portMAX_DELAY);
    if (out->check_ok) s_info.last_check_at = out->check_at;
    const char *res =
        valid_result_token(out->result) ? out->result : "check_failed";
    snprintf(s_info.last_result, sizeof(s_info.last_result), "%s", res);
    Preferences p;
    bool ok = false;
    if (p.begin(AU_NVS_NS, false)) {
        bool ok1 = true, ok2 = true;
        if (out->check_ok) {
            ok1 = p.putUInt(AU_NVS_KEY_LAST_CHECK, s_info.last_check_at) > 0;
        }
        ok2 = p.putString(AU_NVS_KEY_LAST_RESULT, s_info.last_result) > 0;
        p.end();
        ok = ok1 && ok2;
    }
    if (result_out && result_cap)
        snprintf(result_out, result_cap, "%s", s_info.last_result);
    if (sha_out && sha_cap)
        snprintf(sha_out, sha_cap, "%s", s_info.installed_sha);
    if (check_at_out) *check_at_out = s_info.last_check_at;
    xSemaphoreGive(s_mu);
    if (!ok) Serial.println("[autoupd] NVS result write failed");
}

static void auto_update_task(void *arg) {
    (void)arg;
    for (;;) {
        au_req_t op = AU_REQ_NONE;
        uint32_t wait_ms = 1000;

        ensure_mu();
        xSemaphoreTake(s_mu, portMAX_DELAY);
        uint64_t now = now_ms64();
        if (s_req != AU_REQ_NONE) {
            op = s_req;
            s_req = AU_REQ_NONE;
            s_info.busy = true;
        } else if (!s_info.busy && s_info.enabled &&
                   now >= s_next_auto_ms) {
            if (WiFi.status() == WL_CONNECTED) {
                op = AU_REQ_AUTO;
                s_info.busy = true;
            } else {
                s_next_auto_ms = now + AU_RETRY_MS;
            }
        }
        if (op == AU_REQ_NONE && !s_info.busy) {
            if (s_info.enabled) {
                if (s_next_auto_ms > now) {
                    uint64_t diff = s_next_auto_ms - now;
                    wait_ms = (diff > 60000ULL) ? 60000u
                                                : (uint32_t)diff;
                    if (wait_ms < 50u) wait_ms = 50u;
                } else {
                    wait_ms = 1000u;
                }
            } else {
                wait_ms = 60000u;
            }
        }
        xSemaphoreGive(s_mu);

        if (op == AU_REQ_NONE) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_ms));
            continue;
        }

        char base[sizeof(s_base_url)];
        xSemaphoreTake(s_mu, portMAX_DELAY);
        snprintf(base, sizeof(base), "%s", s_base_url);
        xSemaphoreGive(s_mu);

        au_outcome out;
        memset(&out, 0, sizeof(out));
        if (op == AU_REQ_CHECK) {
            op_check(base, &out);
        } else if (op == AU_REQ_ROLLBACK) {
            op_rollback(base, &out);
        } else {
            op_update(base, &out);
        }

        char result[AU_RESULT_STR_MAX];
        char sha[AU_SHA_HEX_MAX];
        uint32_t check_at = 0;
        commit_outcome(&out, result, sizeof(result), sha, sizeof(sha),
                       &check_at);

        xSemaphoreTake(s_mu, portMAX_DELAY);
        if (op == AU_REQ_AUTO) {
            bool ok_res = (strcmp(result, "updated") == 0) ||
                          (strcmp(result, "up_to_date") == 0);
            uint64_t t = now_ms64();
            uint64_t next = ok_res
                                ? (uint64_t)s_info.interval_h * 3600000ULL
                                : (uint64_t)AU_RETRY_MS;
            s_next_auto_ms = t + next;
        }
        s_info.busy = false;
        xSemaphoreGive(s_mu);

        Serial.printf("[autoupd] result=%s installed_sha=%s last_check_at=%u\n",
                      result, sha[0] ? sha : "none",
                      (unsigned)check_at);
        char ev[192];
        snprintf(ev, sizeof(ev),
                 "update_result result=%s installed_sha=%s last_check_at=%u",
                 result, sha[0] ? sha : "none", (unsigned)check_at);
        serial_emit_event(ev);
    }
}

void auto_update_init(bool arm_now) {
    ensure_mu();
    load_config();
    configTime(0, 0, "pool.ntp.org", "time.google.com");
    if (!s_task) {
        s_next_auto_ms = arm_now ? (now_ms64() + AU_BOOT_DELAY_MS) : UINT64_MAX;
        BaseType_t ok = xTaskCreatePinnedToCore(
            auto_update_task, "autoupd", AU_TASK_STACK, NULL, AU_TASK_PRIO,
            &s_task, tskNO_AFFINITY);
        if (ok != pdPASS) {
            s_task = NULL;
            Serial.println("[autoupd] task create failed");
        }
    } else if (arm_now) {
        s_next_auto_ms = now_ms64() + AU_BOOT_DELAY_MS;
    }
    Serial.printf(
        "[autoupd] init: enabled=%u interval_h=%u installed_sha=%.16s "
        "base=%s\n",
        (unsigned)(s_info.enabled ? 1 : 0), (unsigned)s_info.interval_h,
        s_info.installed_sha[0] ? s_info.installed_sha : "none", s_base_url);
}

void auto_update_arm(void) {
    ensure_mu();
    xSemaphoreTake(s_mu, portMAX_DELAY);
    s_next_auto_ms = now_ms64() + AU_BOOT_DELAY_MS;
    xSemaphoreGive(s_mu);
    if (s_task) xTaskNotifyGive(s_task);
}

static bool queue_request(au_req_t req) {
    ensure_mu();
    if (!s_task) return false;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    if (s_info.busy || s_req != AU_REQ_NONE) {
        xSemaphoreGive(s_mu);
        return false;
    }
    s_info.busy = true;
    s_req = req;
    xSemaphoreGive(s_mu);
    xTaskNotifyGive(s_task);
    return true;
}

bool auto_update_request_check(void) {
    return queue_request(AU_REQ_CHECK);
}

bool auto_update_request_update(void) {
    return queue_request(AU_REQ_UPDATE);
}

bool auto_update_request_rollback(void) {
    return queue_request(AU_REQ_ROLLBACK);
}
