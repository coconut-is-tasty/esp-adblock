/* serial_cmd.cpp - non-blocking USB-serial command handling. */
#include "serial_cmd.h"

#include <Arduino.h>
#include <esp_heap_caps.h>

#include "auto_update.h"
#include "blocklist_store.h"
#include "dns_server.h"
#include "doh.h"
#include "hostname.h"
#include "mdns_adv.h"
#include "serial_proto.h"
#include "tcp_relay.h"
#include "upload_token.h"
#include "wifi_creds.h"

#include <string.h>

/* Line assembly: bounded, never grows. A command line is at most a few hundred
 * bytes; anything longer is discarded up to the next newline. */
#define LINE_MAX 320
static char s_line[LINE_MAX];
static size_t s_line_len = 0;
static bool s_line_overflow = false;

static volatile bool s_reconnect_req = false;

void serial_cmd_init(void) {
    s_line_len = 0;
    s_line_overflow = false;
    s_reconnect_req = false;
}

void serial_emit_event(const char *text) {
    if (!text) return;
    Serial.print("EVENT ");
    Serial.println(text);
}

bool serial_take_reconnect_request(void) {
    if (s_reconnect_req) {
        s_reconnect_req = false;
        return true;
    }
    return false;
}

void serial_request_reconnect(void) { s_reconnect_req = true; }

/* ---- response helpers ---- */
static void resp_ok(const char *tail) {
    if (tail && *tail)
        Serial.printf("OK %s\n", tail);
    else
        Serial.println("OK");
}
static void resp_err(const char *tail) {
    Serial.printf("ERR %s\n", tail ? tail : "bad_args");
}

static void format_ip(const uint8_t a[4], char *out, size_t cap) {
    snprintf(out, cap, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
}

static bool parse_ip(const char *s, uint8_t out[4]) {
    if (!sp_valid_ipv4(s)) return false;
    unsigned a, b, c, d;
    if (sscanf(s, "%u.%u.%u.%u", &a, &b, &c, &d) != 4) return false;
    out[0] = (uint8_t)a; out[1] = (uint8_t)b; out[2] = (uint8_t)c; out[3] = (uint8_t)d;
    return true;
}

/* Strict unsigned decimal (digits only, no sign/space, 32-bit range). */
static bool parse_u32_strict(const char *s, uint32_t *out) {
    if (!s || *s < '0' || *s > '9') return false;
    uint64_t v = 0;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9') return false;
        v = v * 10u + (uint64_t)(*p - '0');
        if (v > 0xFFFFFFFFull) return false;
    }
    *out = (uint32_t)v;
    return true;
}

/* ---- command handlers ---- */
static void cmd_ping(void) { resp_ok("pong"); }

static void cmd_stats(void) {
    dns_stats s;
    dns_server_stats(&s);
    auto_update_info au;
    auto_update_get_info(&au);
    doh_info di;
    doh_get_info(&di);
    char bl[16], heap[16], ps[16], up[16], tcp[8];
    snprintf(bl, sizeof(bl), "%u", (unsigned)blocklist_store_count());
    snprintf(heap, sizeof(heap), "%u", (unsigned)ESP.getFreeHeap());
    snprintf(ps, sizeof(ps), "%u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    snprintf(up, sizeof(up), "%u", (unsigned)millis());
    snprintf(tcp, sizeof(tcp), "%d", tcp_relay_active());
    char q[16], b[16], f[16], fo[16], c[16], e[16];
    snprintf(q, sizeof(q), "%u", (unsigned)s.queries);
    snprintf(b, sizeof(b), "%u", (unsigned)s.blocked);
    snprintf(f, sizeof(f), "%u", (unsigned)s.forwarded);
    snprintf(fo, sizeof(fo), "%u", (unsigned)s.forwarded_ok);
    snprintf(c, sizeof(c), "%u", (unsigned)s.cached);
    snprintf(e, sizeof(e), "%u", (unsigned)s.errors);
    char lc[16];
    snprintf(lc, sizeof(lc), "%u", (unsigned)au.last_check_at);
    const char *installed = au.installed_sha[0] ? au.installed_sha : "none";
    const char *last_result = au.last_result[0] ? au.last_result : "never";
    char dok[16], derr[16], dfb[16], dconn[16];
    snprintf(dok, sizeof(dok), "%u", (unsigned)di.ok);
    snprintf(derr, sizeof(derr), "%u", (unsigned)di.err);
    snprintf(dfb, sizeof(dfb), "%u", (unsigned)di.fallback);
    snprintf(dconn, sizeof(dconn), "%u", (unsigned)di.conns);

    const char *kv[][2] = {
        {"queries", q}, {"blocked", b}, {"forwarded", f},
        {"forwarded_ok", fo}, {"cached", c}, {"errors", e},
        {"tcp", tcp}, {"blocklist", bl}, {"heap_free", heap},
        {"psram_free", ps}, {"uptime_ms", up},
        {"last_check_at", lc}, {"last_result", last_result},
        {"installed_sha", installed},
        {"doh_ok", dok}, {"doh_err", derr}, {"doh_fallback", dfb},
        {"doh_conns", dconn},
    };
    char out[640];
    if (proto_format_resp(out, sizeof(out), "OK", kv, sizeof(kv) / sizeof(kv[0])))
        Serial.println(out);
    else
        resp_err("stats_format");
}

static void cmd_wifi_get(void) {
    wifi_creds c;
    if (!wifi_creds_load(&c)) {
        resp_ok("none");
        return;
    }
    char qssid[2 * WIFI_CREDS_MAX_SSID + 4];
    if (!sp_quote(qssid, sizeof(qssid), c.ssid)) {
        resp_err("ssid_format");
        return;
    }
    char ip[20] = "0.0.0.0", gw[20] = "0.0.0.0", mask[20] = "0.0.0.0";
    if (c.use_static) {
        format_ip(c.ip, ip, sizeof(ip));
        format_ip(c.gw, gw, sizeof(gw));
        format_ip(c.mask, mask, sizeof(mask));
    }
    const char *kv[][2] = {
        {"ssid", qssid},
        {"mode", c.use_static ? "static" : "dhcp"},
        {"ip", ip}, {"gw", gw}, {"mask", mask},
    };
    char out[200];
    if (proto_format_resp(out, sizeof(out), "OK", kv, sizeof(kv) / sizeof(kv[0])))
        Serial.println(out);
    else
        resp_err("wifi_get_format");
}

static void cmd_wifi_set(const sp_line *l) {
    /* WIFI_SET "<ssid>" "<pass>" */
    if (l->argc != 2) { resp_err("need 2 args: ssid pass"); return; }
    if (l->args[0][0] == '\0' || strlen(l->args[0]) > WIFI_CREDS_MAX_SSID) {
        resp_err("ssid_length"); return;
    }
    if (strlen(l->args[1]) > WIFI_CREDS_MAX_PASS) { resp_err("pass_length"); return; }

    wifi_creds c;
    memset(&c, 0, sizeof(c));
    strncpy(c.ssid, l->args[0], WIFI_CREDS_MAX_SSID);
    strncpy(c.pass, l->args[1], WIFI_CREDS_MAX_PASS);
    c.use_static = false;
    if (!wifi_creds_save(&c)) { resp_err("nvs_write"); return; }
    s_reconnect_req = true;
    resp_ok("saved");
}

static void cmd_wifi_set_static(const sp_line *l) {
    /* WIFI_SET_STATIC "<ssid>" "<pass>" <ip> <gw> <mask> */
    if (l->argc != 5) { resp_err("need 5 args: ssid pass ip gw mask"); return; }
    if (l->args[0][0] == '\0' || strlen(l->args[0]) > WIFI_CREDS_MAX_SSID) {
        resp_err("ssid_length"); return;
    }
    if (strlen(l->args[1]) > WIFI_CREDS_MAX_PASS) { resp_err("pass_length"); return; }

    uint8_t ip[4], gw[4], mask[4];
    if (!parse_ip(l->args[2], ip)) { resp_err("bad_ip"); return; }
    if (!parse_ip(l->args[3], gw)) { resp_err("bad_gw"); return; }
    if (!parse_ip(l->args[4], mask)) { resp_err("bad_mask"); return; }

    wifi_creds c;
    memset(&c, 0, sizeof(c));
    strncpy(c.ssid, l->args[0], WIFI_CREDS_MAX_SSID);
    strncpy(c.pass, l->args[1], WIFI_CREDS_MAX_PASS);
    c.use_static = true;
    memcpy(c.ip, ip, 4);
    memcpy(c.gw, gw, 4);
    memcpy(c.mask, mask, 4);
    if (!wifi_creds_save(&c)) { resp_err("nvs_write"); return; }
    s_reconnect_req = true;
    resp_ok("saved");
}

static void cmd_wifi_clear(void) {
    if (!wifi_creds_clear()) { resp_err("nvs_write"); return; }
    /* Do NOT reboot: the console may immediately send a new WIFI_SET. */
    resp_ok("cleared");
}

static void cmd_reboot(void) {
    resp_ok("rebooting");
    Serial.flush();
    delay(50); /* let the OK line drain; this is a terminal command */
    ESP.restart();
}

static void cmd_token_get(void) {
    char tok[UPLOAD_TOKEN_MAX + 1];
    if (!upload_token_get(tok, sizeof(tok))) {
        resp_ok("none");
        return;
    }
    char q[2 * UPLOAD_TOKEN_MAX + 4];
    if (!sp_quote(q, sizeof(q), tok)) { resp_err("token_format"); return; }
    char out[200];
    const char *kv[][2] = {{"token", q}};
    if (proto_format_resp(out, sizeof(out), "OK", kv, 1))
        Serial.println(out);
    else
        resp_err("token_format");
}

static void cmd_token_set(const sp_line *l) {
    if (l->argc != 1) { resp_err("need 1 arg: token"); return; }
    if (!sp_valid_token(l->args[0])) { resp_err("token_length"); return; }
    if (!upload_token_set(l->args[0])) { resp_err("nvs_write"); return; }
    resp_ok("saved");
}

static void cmd_update_check(void) {
    if (auto_update_request_check()) resp_ok("started");
    else resp_err("busy");
}

static void cmd_update_now(void) {
    if (auto_update_request_update()) resp_ok("started");
    else resp_err("busy");
}

static void cmd_list_rollback(void) {
    if (auto_update_request_rollback()) resp_ok("started");
    else resp_err("busy");
}

static void cmd_autoupd_get(void) {
    auto_update_info au;
    auto_update_get_info(&au);
    char en[4], iv[16], busy[4];
    snprintf(en, sizeof(en), "%u", (unsigned)(au.enabled ? 1 : 0));
    snprintf(iv, sizeof(iv), "%u", (unsigned)au.interval_h);
    snprintf(busy, sizeof(busy), "%u", (unsigned)(au.busy ? 1 : 0));
    const char *kv[][2] = {
        {"enabled", en}, {"interval_h", iv}, {"busy", busy},
    };
    char out[128];
    if (proto_format_resp(out, sizeof(out), "OK", kv, sizeof(kv) / sizeof(kv[0])))
        Serial.println(out);
    else
        resp_err("autoupd_format");
}

static void cmd_autoupd_set(const sp_line *l) {
    if (l->argc != 2) { resp_err("need 2 args: enabled interval_h"); return; }
    if (strcmp(l->args[0], "0") != 0 && strcmp(l->args[0], "1") != 0) {
        resp_err("bad_enabled");
        return;
    }
    uint32_t iv = 0;
    if (!parse_u32_strict(l->args[1], &iv)) { resp_err("bad_interval"); return; }
    if (iv < AU_INTERVAL_MIN_H || iv > AU_INTERVAL_MAX_H) {
        resp_err("interval_range");
        return;
    }
    if (!auto_update_set(l->args[0][0] == '1', iv)) {
        resp_err("nvs_write");
        return;
    }
    resp_ok("saved");
}

static void cmd_hostname_get(void) {
    char host[HOSTNAME_MAX + 1];
    hostname_store_get(host, sizeof(host));
    const char *kv[][2] = {{"hostname", host}};
    char out[96];
    if (proto_format_resp(out, sizeof(out), "OK", kv, 1))
        Serial.println(out);
    else
        resp_err("hostname_format");
}

static void cmd_hostname_set(const sp_line *l) {
    if (l->argc != 1) { resp_err("need 1 arg: hostname"); return; }
    char norm[HOSTNAME_MAX + 1];
    int r = hostname_store_set(l->args[0], norm, sizeof(norm));
    if (r == 0) { resp_err("bad_hostname"); return; }
    if (r < 0) { resp_err("nvs_write"); return; }
    mdns_adv_hostname_changed();
    char tail[80];
    snprintf(tail, sizeof(tail), "saved hostname=%s", norm);
    resp_ok(tail);
}

static void cmd_doh_get(void) {
    doh_info di;
    doh_get_info(&di);
    char en[4], conns[16], ok[16], err[16], fb[16];
    snprintf(en, sizeof(en), "%u", (unsigned)(di.enabled ? 1 : 0));
    snprintf(conns, sizeof(conns), "%u", (unsigned)di.conns);
    snprintf(ok, sizeof(ok), "%u", (unsigned)di.ok);
    snprintf(err, sizeof(err), "%u", (unsigned)di.err);
    snprintf(fb, sizeof(fb), "%u", (unsigned)di.fallback);
    const char *kv[][2] = {
        {"enabled", en}, {"url", di.url}, {"state", di.state},
        {"conns", conns}, {"ok", ok}, {"err", err}, {"fallback", fb},
    };
    char out[400];
    if (proto_format_resp(out, sizeof(out), "OK", kv,
                          sizeof(kv) / sizeof(kv[0])))
        Serial.println(out);
    else
        resp_err("doh_format");
}

static void cmd_doh_set(const sp_line *l) {
    /* DOH_SET <0|1> [url] */
    if (l->argc != 1 && l->argc != 2) {
        resp_err("need 1-2 args: enabled [url]");
        return;
    }
    if (strcmp(l->args[0], "0") != 0 && strcmp(l->args[0], "1") != 0) {
        resp_err("bad_enabled");
        return;
    }
    const char *url = (l->argc == 2) ? l->args[1] : NULL;
    doh_set_rc rc = doh_set_config(l->args[0][0] == '1', url);
    switch (rc) {
    case DOH_SET_OK: resp_ok("saved"); break;
    case DOH_SET_BAD_URL: resp_err("bad_url"); break;
    case DOH_SET_PSRAM_REQUIRED: resp_err("psram_required"); break;
    default: resp_err("nvs_write"); break;
    }
}

/* Dispatch a fully parsed line. */
static void dispatch(const sp_line *l) {
    switch (l->id) {
    case SP_CMD_PING: cmd_ping(); break;
    case SP_CMD_STATS: cmd_stats(); break;
    case SP_CMD_WIFI_GET: cmd_wifi_get(); break;
    case SP_CMD_WIFI_SET: cmd_wifi_set(l); break;
    case SP_CMD_WIFI_SET_STATIC: cmd_wifi_set_static(l); break;
    case SP_CMD_WIFI_CLEAR: cmd_wifi_clear(); break;
    case SP_CMD_REBOOT: cmd_reboot(); break;
    case SP_CMD_TOKEN_GET: cmd_token_get(); break;
    case SP_CMD_TOKEN_SET: cmd_token_set(l); break;
    case SP_CMD_UPDATE_CHECK: cmd_update_check(); break;
    case SP_CMD_UPDATE_NOW: cmd_update_now(); break;
    case SP_CMD_LIST_ROLLBACK: cmd_list_rollback(); break;
    case SP_CMD_AUTOUPD_GET: cmd_autoupd_get(); break;
    case SP_CMD_AUTOUPD_SET: cmd_autoupd_set(l); break;
    case SP_CMD_HOSTNAME_GET: cmd_hostname_get(); break;
    case SP_CMD_HOSTNAME_SET: cmd_hostname_set(l); break;
    case SP_CMD_DOH_GET: cmd_doh_get(); break;
    case SP_CMD_DOH_SET: cmd_doh_set(l); break;
    default:
        Serial.printf("ERR unknown_cmd %s\n", l->verb[0] ? l->verb : "?");
        break;
    }
}

/* Process one complete line (already stripped of CR/LF). */
static void handle_line(const char *line, size_t len) {
    sp_line l;
    sp_result r = proto_parse(line, len, &l);
    if (r == SP_ERR_EMPTY) return; /* blank line: ignore silently */
    if (r != SP_OK) {
        Serial.printf("ERR bad_args parse_%d\n", (int)r);
        return;
    }
    dispatch(&l);
}

void serial_cmd_poll(void) {
    /* Drain everything available without blocking. */
    while (Serial.available() > 0) {
        int ci = Serial.read();
        if (ci < 0) break;
        char ch = (char)ci;

        if (ch == '\n' || ch == '\r') {
            if (s_line_overflow) {
                /* Drop the over-long line, report once. */
                s_line_overflow = false;
                s_line_len = 0;
                Serial.println("ERR bad_args line_too_long");
                continue;
            }
            if (s_line_len == 0) continue; /* empty line */
            s_line[s_line_len] = '\0';
            handle_line(s_line, s_line_len);
            s_line_len = 0;
            continue;
        }

        if (s_line_overflow) continue; /* discarding until newline */
        if (s_line_len + 1 >= LINE_MAX) {
            s_line_overflow = true;
            s_line_len = 0;
            continue;
        }
        s_line[s_line_len++] = ch;
    }
}
