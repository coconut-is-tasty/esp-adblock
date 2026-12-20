/* mdns_adv.cpp - mDNS / DNS-SD responder glue (ESPmDNS only, no new deps). */
#include "mdns_adv.h"

#include <Arduino.h>
#include <ESPmDNS.h>
#include <Preferences.h>

#include <string.h>

#include "board_config.h"
#include "hostname.h"

#define MDNS_CFG_NS "cfg"
#define MDNS_CFG_KEY "hostname"
#define MDNS_SERVICE "_http"
#define MDNS_PROTO "_tcp"
#define MDNS_PORT 8080
#define MDNS_INSTANCE "ESP-Adblock admin"
#define MDNS_VER "M6"

static bool s_started = false;

/* ---- NVS cfg/hostname backend for the pure-C hostname module ---- */
static int nvs_hostname_load(char *out, size_t cap, void *ctx) {
  (void)ctx;
  if (!out || cap == 0) return 0;
  Preferences p;
  if (!p.begin(MDNS_CFG_NS, true)) return 0;
  String s = p.getString(MDNS_CFG_KEY, "");
  p.end();
  if (s.length() == 0 || s.length() >= cap) return 0;
  memcpy(out, s.c_str(), s.length() + 1);
  return 1;
}

static int nvs_hostname_save(const char *value, void *ctx) {
  (void)ctx;
  if (!value || !*value) return 0;
  Preferences p;
  if (!p.begin(MDNS_CFG_NS, false)) return 0;
  size_t n = p.putString(MDNS_CFG_KEY, value);
  p.end();
  return n == strlen(value) ? 1 : 0;
}

void mdns_adv_init(void) {
  hostname_store st;
  st.load = nvs_hostname_load;
  st.save = nvs_hostname_save;
  st.ctx = nullptr;
  hostname_set_store(&st);
}

void mdns_adv_start(void) {
  char host[HOSTNAME_MAX + 1];
  hostname_store_get(host, sizeof(host));

  if (s_started) {
    MDNS.end();
    s_started = false;
    delay(20); /* let mdns_free settle before re-init */
  }
  if (!MDNS.begin(host)) {
    Serial.printf("[mdns] begin FAILED host=%s.local\n", host);
    return;
  }
  MDNS.setInstanceName(MDNS_INSTANCE);
  bool svc_ok = MDNS.addService("http", "tcp", MDNS_PORT);
  if (svc_ok) {
    MDNS.addServiceTxt("http", "tcp", "board", board_selected_id());
    MDNS.addServiceTxt("http", "tcp", "ver", MDNS_VER);
    esp_err_t ie = mdns_service_instance_name_set(MDNS_SERVICE, MDNS_PROTO,
                                                  MDNS_INSTANCE);
    if (ie != ESP_OK)
      Serial.printf("[mdns] instance name set FAILED err=%d\n", (int)ie);
  }
  s_started = true;
  Serial.printf(
      "[mdns] host=%s.local url=http://%s.local:%u service=%s.%s "
      "instance=\"%s\" board=%s ver=%s records=A+AAAA%s\n",
      host, host, (unsigned)MDNS_PORT, MDNS_SERVICE, MDNS_PROTO,
      MDNS_INSTANCE, board_selected_id(), MDNS_VER,
      svc_ok ? "" : " (service FAILED)");
}

void mdns_adv_hostname_changed(void) {
  if (s_started) mdns_adv_start();
}
