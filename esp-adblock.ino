/*
 * esp-adblock - M4 sketch for Seeed XIAO ESP32-C5.
 *
 * Wi-Fi STA (runtime-provisioned via soft-AP -> NVS) + UDP:53 sinkhole
 * (forward/relay, ID rewrite, PSRAM LRU cache) + TCP:53 relay + LAN admin server
 * (:8080 /stats, /upload, /reset-wifi). Single-core: one select() loop in loop().
 *
 * M3 hardening: task watchdog, Wi-Fi-loss reconnect/restart, daily reboot.
 * M4: no baked Wi-Fi credentials - first boot opens "esp-adblock-setup" AP.
 *
 * Repo: https://github.com/coconut-is-tasty/esp-adblock
 * secrets.h holds only the upload TOKEN (Wi-Fi is provisioned at runtime).
 */
#include <Arduino.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_partition.h>
#include <esp_task_wdt.h>
#include <esp_wifi.h>

#include "secrets.h"

#include "src/admin_http.h"
#include "src/auto_update.h"
#include "src/blocklist_lookup.h"
#include "src/blocklist_store.h"
#include "src/dns_server.h"
#include "src/doh.h"
#include "src/embedded_list.h"
#include "src/hash.h"
#include "src/mdns_adv.h"
#include "src/provision.h"
#include "src/serial_cmd.h"
#include "src/tcp_relay.h"
#include "src/upload_token.h"
#include "src/wifi_creds.h"
#include "src/board_config.h"
#if defined(ESPBOARD_OLED)
#include "src/oled.h"
#endif

/* ---- Hardening configuration ---- */
#define WDT_TIMEOUT_S 30
#define WIFI_RETRY_MS 20000UL                /* reconnect check interval */
#define WIFI_LOST_RESTART_MS (5UL * 60000UL) /* 5 min offline -> restart */
#define DAILY_REBOOT_MS (24UL * 60UL * 60UL * 1000UL)

/* Hardware re-provision: hold BOOT (GPIO0) low at reset, or press+hold >5s. */
#define BOOT_BTN_PIN 0
#define BOOT_HOLD_MS 5000UL

static unsigned long g_wifi_lost_since = 0;
static unsigned long g_boot_ms = 0;
static bool g_sta_connecting = false;   /* non-blocking boot connect in flight */
static unsigned long g_connect_started = 0;
static bool g_ready_printed = false;

#define WIFI_CONNECT_TIMEOUT_MS 30000UL /* then fall back to provisioning */

/* Print the [ready] line once: after the station connects, or immediately when
 * the board is serving in provisioning mode. */
static void print_ready_once() {
  if (g_ready_printed) return;
  g_ready_printed = true;
  Serial.printf(
      "[ready] esp-adblock serving UDP:53 + TCP:53, admin :8080 (board=%s)\n",
      board_selected_id());
}

/* BOOT button held low at reset -> force provisioning. */
static bool boot_button_held_at_startup() {
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);
  delay(5);
  return digitalRead(BOOT_BTN_PIN) == LOW;
}

static void apply_creds_ip(const wifi_creds *c) {
  if (c->use_static) {
    IPAddress ip(c->ip[0], c->ip[1], c->ip[2], c->ip[3]);
    IPAddress gw(c->gw[0], c->gw[1], c->gw[2], c->gw[3]);
    IPAddress mask(c->mask[0], c->mask[1], c->mask[2], c->mask[3]);
    WiFi.config(ip, gw, mask, IPAddress(1, 1, 1, 1));
  }
}

static void report_psram(const char *where) {
  if (!psramFound()) {
    Serial.printf("[psram] NOT FOUND at %s\n", where);
    return;
  }
  size_t caps_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  size_t caps_total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
  Serial.printf(
      "[psram] %s: heap_caps total=%u B (%.1f MB)  free=%u B (%.1f MB)\n",
      where, (unsigned)caps_total, caps_total / 1048576.0, (unsigned)caps_free,
      caps_free / 1048576.0);
}

static void report_partitions() {
  const esp_partition_t *b = esp_partition_find_first(
      ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "blocks");
  if (b) {
    Serial.printf("[part] blocks @ 0x%08x size=%u (0x%x)\n",
                  (unsigned)b->address, (unsigned)b->size, (unsigned)b->size);
  } else {
    Serial.println("[part] blocks NOT FOUND");
  }
}

/* Load creds from NVS, else optional compiled DEFAULT_* fallback. Returns true
 * if some credentials were available to try. Fills *c. */
static bool resolve_creds(wifi_creds *c) {
  if (wifi_creds_load(c)) {
    Serial.printf("[wifi] NVS creds: ssid='%s' (%s)\n", c->ssid,
                  c->use_static ? "static" : "DHCP");
    return true;
  }
#ifdef ESPHOLE_DEFAULT_SSID
  memset(c, 0, sizeof(*c));
  strncpy(c->ssid, ESPHOLE_DEFAULT_SSID, WIFI_CREDS_MAX_SSID);
#ifdef ESPHOLE_DEFAULT_PASS
  strncpy(c->pass, ESPHOLE_DEFAULT_PASS, WIFI_CREDS_MAX_PASS);
#endif
#ifdef ESPHOLE_DEFAULT_STATIC
  c->use_static = (ESPHOLE_DEFAULT_STATIC != 0);
#endif
  IPAddress ip, gw, mask;
#ifdef ESPHOLE_DEFAULT_IP
  ip.fromString(ESPHOLE_DEFAULT_IP);
  memcpy(c->ip, (uint8_t *)&ip, 4);
#endif
#ifdef ESPHOLE_DEFAULT_GW
  gw.fromString(ESPHOLE_DEFAULT_GW);
  memcpy(c->gw, (uint8_t *)&gw, 4);
#endif
#ifdef ESPHOLE_DEFAULT_MASK
  mask.fromString(ESPHOLE_DEFAULT_MASK);
  memcpy(c->mask, (uint8_t *)&mask, 4);
#endif
  Serial.println("[wifi] no NVS creds; using compiled DEFAULT_* fallback");
  return true;
#else
  return false;
#endif
}

/* Start the STA connection WITHOUT blocking. The loop() station transition
 * emits the connected event, arms DoH/auto-update, refreshes mDNS and prints
 * [ready]. This keeps the serial console (PING/STATS) responsive during the
 * 1-3 s Wi-Fi join, so the site never mistakes a connecting board for a
 * frozen one and pulses RTS (which hard-resets native-USB boards). */
static void wifi_start(const wifi_creds *c) {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  apply_creds_ip(c);
  WiFi.begin(c->ssid, c->pass);
  Serial.printf("[wifi] connecting to %s ...\n", c->ssid);
}

/* Non-blocking Wi-Fi supervision; restarts if offline too long. */
static void wifi_supervise() {
  static unsigned long last_check = 0;
  if (millis() - last_check < WIFI_RETRY_MS)
    return;
  last_check = millis();

  if (WiFi.status() == WL_CONNECTED) {
    g_wifi_lost_since = 0;
    return;
  }
  if (g_wifi_lost_since == 0)
    g_wifi_lost_since = millis();
  Serial.println("[wifi] link down - attempting reconnect");
  WiFi.reconnect();

  if (millis() - g_wifi_lost_since > WIFI_LOST_RESTART_MS) {
    Serial.println("[wifi] offline too long -> restarting");
    delay(50);
    ESP.restart();
  }
}

void setup() {
  Serial.begin(115200);
  delay(600);
  g_boot_ms = millis();
  serial_cmd_init();
  mdns_adv_init(); /* install NVS cfg/hostname store before any command */
  Serial.println();
  Serial.printf("=== esp-adblock M6 (%s) ===\n", board_selected_label());
  Serial.printf("[sys] cores=%d freq=%u MHz\n", ESP.getChipCores(),
                (unsigned)ESP.getCpuFreqMHz());
  Serial.printf("[board] id=%s flash=%u psram=%u\n", board_selected_id(),
                (unsigned)ESP.getFlashChipSize(),
                (unsigned)(psramFound() ? ESP.getPsramSize() : 0));

  /* Per-device upload token: load from NVS (generate+print once on first boot). */
  {
    char tok[UPLOAD_TOKEN_MAX + 1];
    upload_token_init(tok, sizeof(tok));
  }

  report_psram("boot");
  report_partitions();

  /* Seed the RAM fallback list from the embedded table. */
  blocklist_store_set_emulated(embedded_blocklist, embedded_blocklist_count);
  Serial.printf("[blocklist] embedded hashes=%u\n",
                (unsigned)embedded_blocklist_count);

  /* Try the real partition (valid ESPH header -> use it; else embedded). */
  blocklist_store_init();
  Serial.printf("[blocklist] active count=%u\n",
                (unsigned)blocklist_store_count());

  /* ---- M4: runtime Wi-Fi provisioning ---- */
  bool force_prov = boot_button_held_at_startup();
  if (force_prov) Serial.println("[wifi] BOOT held at reset -> provisioning");

  wifi_creds c;
  bool have = false;
  if (!force_prov) {
    have = resolve_creds(&c);
    if (!have) {
      Serial.println("[wifi] no credentials -> provisioning mode");
    } else {
      /* Non-blocking join: the serial console answers PING/STATS during the
       * 1-3 s Wi-Fi connect (no delay()/wait loop here). */
      wifi_start(&c);
      g_sta_connecting = true;
      g_connect_started = millis();
    }
  }

  bool prov_mode = false;
  if (!have) {
    /* Soft-AP setup portal runs alongside the normal services (non-blocking):
     * serial WIFI_SET or the web portal switches the board to STA mode. */
    prov_mode = true;
    serial_emit_event("prov_started");
    provision_start();
  }

  if (dns_server_init() != 0)
    Serial.println("[dns] init FAILED");
  if (tcp_relay_init() != 0)
    Serial.println("[tcp] init FAILED");
  if (admin_http_init() != 0)
    Serial.println("[http] init FAILED");

  /* Task watchdog: IDF may already have initialized TWDT at boot
   * (CONFIG_ESP_TASK_WDT_INIT); reconfigure instead of re-initializing, then
   * subscribe the loop task once. */
  esp_task_wdt_config_t wdt_cfg = {};
  wdt_cfg.timeout_ms = WDT_TIMEOUT_S * 1000;
  wdt_cfg.idle_core_mask = 0;
  wdt_cfg.trigger_panic = true;
  esp_err_t wdt_st = esp_task_wdt_status(NULL);
  esp_err_t wdt_err = (wdt_st == ESP_ERR_INVALID_STATE)
                          ? esp_task_wdt_init(&wdt_cfg)
                          : esp_task_wdt_reconfigure(&wdt_cfg);
  if (wdt_err != ESP_OK) {
    Serial.printf("[wdt] config FAILED: %s\n", esp_err_to_name(wdt_err));
  } else if (wdt_st != ESP_OK) {
    wdt_err = esp_task_wdt_add(NULL); /* subscribe the current (loop) task */
    if (wdt_err != ESP_OK) {
      Serial.printf("[wdt] subscribe FAILED: %s\n", esp_err_to_name(wdt_err));
    }
  }
#if defined(ESPBOARD_OLED)
  {
    const board_spec *bs = board_selected();
    if (bs->oled_present) {
      oled_init(bs->oled_sda, bs->oled_scl, bs->oled_i2c_addr,
                bs->oled_width, bs->oled_height);
      /* Low-priority OLED render task: reads a stats snapshot, never holds the
       * lookup mutex, so it cannot affect DNS latency. */
      xTaskCreatePinnedToCore(
          [](void *) {
            for (;;) {
              dns_stats s;
              dns_server_stats(&s);
              char ip[24];
              IPAddress cur = provision_active() ? WiFi.softAPIP()
                                                 : WiFi.localIP();
              snprintf(ip, sizeof(ip), "%s", cur.toString().c_str());
              oled_show_status(ip, (unsigned)s.blocked, (unsigned)s.queries);
              vTaskDelay(pdMS_TO_TICKS(1000));
            }
          },
          "oled", 2048, nullptr, 1, nullptr, tskNO_AFFINITY);
    }
  }
#endif
  /* M9b: HTTPS blocklist auto-update task (delayed boot + interval checks;
   * manual UPDATE_CHECK/UPDATE_NOW/LIST_ROLLBACK requests arrive over serial).
   * In provisioning mode do not arm the boot check: there is no upstream DNS
   * yet. The loop arms it when the station connects. */
  /* M10b: persistent DoH TLS pool (PSRAM boards; default off on no-PSRAM).
   * Idle during provisioning; the loop arms it on station connect. */
  doh_init(!prov_mode);
  auto_update_init(!prov_mode);
  if (prov_mode) {
    Serial.println(
        "[prov] waiting for credentials (serial WIFI_SET or web portal both live)");
    print_ready_once();
  }
}

/* Non-blocking >5s BOOT-hold detector: forces provisioning at runtime. */
static void boot_button_supervise() {
  static unsigned long pressed_since = 0;
  bool down = (digitalRead(BOOT_BTN_PIN) == LOW);
  if (!down) {
    pressed_since = 0;
    return;
  }
  if (pressed_since == 0) {
    pressed_since = millis();
    return;
  }
  if (millis() - pressed_since >= BOOT_HOLD_MS) {
    Serial.println("[wifi] BOOT held >5s -> clearing creds + provisioning");
    wifi_creds_clear();
    delay(50);
    ESP.restart();
  }
}

void loop() {
  provision_poll();     /* setup portal :80 while provisioning (never blocks) */
  dns_server_poll();
  serial_cmd_poll();    /* non-blocking: drain USB-serial, dispatch commands */
  esp_task_wdt_reset(); /* feed the watchdog each iteration */
  if (!provision_active()) {
    if (!g_sta_connecting) wifi_supervise();
    boot_button_supervise();
  }

  /* Non-blocking boot connect: after 30 s without a link, fall back to the
   * provisioning AP instead of blocking setup() (the old RTS reset loop). */
  if (g_sta_connecting && WiFi.status() != WL_CONNECTED &&
      (unsigned long)(millis() - g_connect_started) >=
          WIFI_CONNECT_TIMEOUT_MS) {
    g_sta_connecting = false;
    Serial.println("[wifi] connect timed out -> provisioning mode");
    serial_emit_event("wifi_failed");
    serial_emit_event("prov_started");
    provision_start();
    Serial.println(
        "[prov] waiting for credentials (serial WIFI_SET or web portal both live)");
    print_ready_once();
  }

  /* Station connect transition (boot, reconnect, or WIFI_SET while the setup
   * AP was up): emit the event once and arm the auto-update schedule. */
  static bool last_sta = false;
  bool sta_now = (WiFi.status() == WL_CONNECTED);
  if (sta_now && !last_sta) {
    g_sta_connecting = false;
    esp_wifi_set_ps(WIFI_PS_NONE);
    g_wifi_lost_since = 0;
    Serial.printf("[Wi-Fi] Connected! IP: %s  RSSI=%d ch=%d\n",
                  WiFi.localIP().toString().c_str(), WiFi.RSSI(),
                  WiFi.channel());
    char ev[80];
    snprintf(ev, sizeof(ev), "wifi_connected ip=%s rssi=%d",
             WiFi.localIP().toString().c_str(), WiFi.RSSI());
    serial_emit_event(ev);
    auto_update_arm();
    doh_arm();
    mdns_adv_start(); /* refresh mDNS on the station interface */
    print_ready_once();
  }
  if (!sta_now && last_sta) {
    doh_disarm();
    Serial.println("[doh] Wi-Fi down -> idle, plain fallback until reconnect");
  }
  last_sta = sta_now;

  /* A WIFI_SET / WIFI_CLEAR arrived over serial (or the setup portal saved
   * credentials): re-read NVS and kick off a NON-BLOCKING (re)connect. During
   * provisioning this also shuts the setup AP and clears the prov state. */
  if (serial_take_reconnect_request()) {
    wifi_creds c;
    bool have_c = wifi_creds_load(&c);
    if (provision_active()) {
      if (have_c) {
        provision_stop();
        Serial.println(
            "[prov] credentials received - leaving provisioning mode");
      } else {
        Serial.println(
            "[prov] reconnect requested without credentials - staying in setup");
      }
    }
    if (have_c) {
      WiFi.mode(WIFI_STA);
      WiFi.setAutoReconnect(true);
      apply_creds_ip(&c);
      WiFi.disconnect(false, false);
      WiFi.begin(c.ssid, c.pass);
      Serial.printf("[wifi] serial reconnect -> %s\n", c.ssid);
    } else if (!provision_active()) {
      Serial.println("[wifi] serial: creds cleared (use BOOT/soft-AP to set new)\n");
      WiFi.disconnect(false, false);
    }
    g_wifi_lost_since = 0;
  }

  /* Daily reboot fallback. */
  if ((unsigned long)(millis() - g_boot_ms) >= DAILY_REBOOT_MS) {
    Serial.println("[sys] daily reboot");
    delay(50);
    ESP.restart();
  }

  static unsigned long last_report = 0;
  if (millis() - last_report > 10000) {
    last_report = millis();
    dns_stats s;
    dns_server_stats(&s);
    doh_info di;
    doh_get_info(&di);
    Serial.printf("[stats] q=%u blk=%u fwd=%u ok=%u cache=%u err=%u tcp=%d "
                  "doh_ok=%u doh_err=%u doh_fb=%u doh_conns=%u "
                  "heap=%u psram=%u\n",
                  (unsigned)s.queries, (unsigned)s.blocked,
                  (unsigned)s.forwarded, (unsigned)s.forwarded_ok,
                  (unsigned)s.cached, (unsigned)s.errors, tcp_relay_active(),
                  (unsigned)di.ok, (unsigned)di.err,
                  (unsigned)di.fallback, (unsigned)di.conns,
                  (unsigned)ESP.getFreeHeap(),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  }
}
