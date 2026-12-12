/* wifi_creds.cpp - NVS-backed Wi-Fi credential store. */
#include "wifi_creds.h"

#include <Arduino.h>
#include <Preferences.h>
#include <string.h>

static const char *NS = "wifi";

bool wifi_creds_load(wifi_creds *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->present = false;

    Preferences p;
    if (!p.begin(NS, /*readOnly=*/true)) {
        return false;
    }
    String ssid = p.getString("ssid", "");
    String pass = p.getString("pass", "");
    out->use_static = p.getBool("use_static", false);
    size_t n = p.getBytes("ip", out->ip, 4);
    size_t n2 = p.getBytes("gw", out->gw, 4);
    size_t n3 = p.getBytes("mask", out->mask, 4);
    p.end();

    if (n != 4) memset(out->ip, 0, 4);
    if (n2 != 4) memset(out->gw, 0, 4);
    if (n3 != 4) memset(out->mask, 0, 4);

    if (ssid.length() == 0 || ssid.length() > WIFI_CREDS_MAX_SSID) {
        return false;
    }
    strncpy(out->ssid, ssid.c_str(), WIFI_CREDS_MAX_SSID);
    out->ssid[WIFI_CREDS_MAX_SSID] = '\0';
    strncpy(out->pass, pass.c_str(), WIFI_CREDS_MAX_PASS);
    out->pass[WIFI_CREDS_MAX_PASS] = '\0';
    out->present = true;
    return true;
}

bool wifi_creds_save(const wifi_creds *c) {
    if (!c) return false;
    if (c->ssid[0] == '\0' || strlen(c->ssid) > WIFI_CREDS_MAX_SSID) return false;
    if (strlen(c->pass) > WIFI_CREDS_MAX_PASS) return false;

    Preferences p;
    if (!p.begin(NS, /*readOnly=*/false)) {
        return false;
    }
    bool ok = true;
    ok &= (p.putString("ssid", c->ssid) > 0) || c->ssid[0] == '\0';
    ok &= p.putString("pass", c->pass) > 0 || c->pass[0] == '\0';
    ok &= p.putBool("use_static", c->use_static);
    if (c->use_static) {
        ok &= p.putBytes("ip", c->ip, 4) == 4;
        ok &= p.putBytes("gw", c->gw, 4) == 4;
        ok &= p.putBytes("mask", c->mask, 4) == 4;
    }
    p.end();
    return ok;
}

bool wifi_creds_clear(void) {
    Preferences p;
    if (!p.begin(NS, /*readOnly=*/false)) {
        return false;
    }
    bool ok = p.clear();
    p.end();
    return ok;
}
