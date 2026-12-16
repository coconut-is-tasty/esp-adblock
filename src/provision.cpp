/* provision.cpp - open soft-AP + :80 setup page; saves creds then reboots to
 * STA. */
#include "provision.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>

#include "serial_cmd.h"
#include "upload_token.h"
#include "wifi_creds.h"

#include <lwip/inet.h>
#include <lwip/sockets.h>

#include <stdlib.h>
#include <string.h>

#define PROV_AP_SSID "esp-adblock-setup"
#define PROV_AP_IP "192.168.4.1"
#define PROV_AP_MASK "255.255.255.0"

#define PROV_LINGER_MS                                                         \
  (5UL * 60UL * 1000UL) /* give up waiting after 5 min? no: stays up */

/* ---- Setup page (PROGMEM). No framework, no CDN. ---- */
static const char PROV_PAGE[] PROGMEM =
    "<!doctype html><html><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>esp-adblock setup</title><style>"
    "body{font-family:system-ui,sans-serif;max-width:420px;margin:2em "
    "auto;padding:0 1em;}"
    "h1{font-size:1.3em}label{display:block;margin:.8em 0 .2em}"
    "input[type=text],input[type=password]{width:100%;padding:.5em;box-sizing:"
    "border-box}"
    "input[type=checkbox]{margin-right:.4em}"
    ".row{display:flex;gap:.5em}.row>div{flex:1}"
    "button{margin-top:1.2em;width:100%;padding:.7em;font-size:1em}"
    "small{color:#666}</style></head><body>"
    "<h1>esp-adblock &mdash; Wi-Fi setup</h1>"
    "<p><small>Connect this device to your Wi-Fi. A 2.4&nbsp;GHz network is "
    "required.</small></p>"
    "<form method=\"POST\" action=\"/wifi\">"
    "<label>Wi-Fi name (SSID)</label>"
    "<input type=\"text\" name=\"ssid\" maxlength=\"32\" required autofocus>"
    "<label>Password</label>"
    "<input type=\"password\" name=\"pass\" maxlength=\"64\">"
    "<label><input type=\"checkbox\" name=\"use_static\" value=\"1\"> Use "
    "static IP</label>"
    "<div class=\"row\">"
    "<div><label>IP</label><input type=\"text\" name=\"ip\" "
    "placeholder=\"192.168.1.53\"></div>"
    "<div><label>Gateway</label><input type=\"text\" name=\"gw\" "
    "placeholder=\"192.168.1.1\"></div>"
    "</div>"
    "<div class=\"row\">"
    "<div><label>Mask</label><input type=\"text\" name=\"mask\" "
    "placeholder=\"255.255.255.0\"></div>"
    "<div></div>"
    "</div>"
    "<label>Upload token (optional, blank = keep/generated)</label>"
    "<input type=\"text\" name=\"token\" maxlength=\"64\" "
    "placeholder=\"leave blank to keep current\">"
    "<button type=\"submit\">Save &amp; connect</button>"
    "</form></body></html>";

static const char PROV_PAGE_DONE_PRE[] PROGMEM =
    "<!doctype html><html><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>Connected</title></head><body "
    "style=\"font-family:system-ui,sans-serif;"
    "max-width:420px;margin:2em auto;padding:0 1em\">"
    "<h1>&#10004; Connected</h1><p>esp-adblock joined <b>";

static const char PROV_PAGE_DONE_SUF[] PROGMEM = "</b>.</p><p>IP address: <b>";

static const char PROV_PAGE_DONE_END[] PROGMEM =
    "</b></p><p>Point your router&rsquo;s DNS / DHCP option&nbsp;6 at this "
    "address. "
    "The setup network is shutting down; reconnect to your normal "
    "Wi-Fi.</p></body></html>";

/* percent-decode into dst (max dstcap-1). Handles '+' as space. */
static size_t urldecode(const char *src, size_t srclen, char *dst,
                        size_t dstcap) {
  size_t o = 0;
  for (size_t i = 0; i < srclen && src[i]; i++) {
    char c = src[i];
    if (c == '+') {
      c = ' ';
    } else if (c == '%' && i + 2 < srclen) {
      auto hex = [](char h) -> int {
        if (h >= '0' && h <= '9')
          return h - '0';
        if (h >= 'a' && h <= 'f')
          return h - 'a' + 10;
        if (h >= 'A' && h <= 'F')
          return h - 'A' + 10;
        return -1;
      };
      int hi = hex(src[i + 1]), lo = hex(src[i + 2]);
      if (hi < 0 || lo < 0) { /* leave literal */
      } else {
        c = (char)((hi << 4) | lo);
        i += 2;
      }
    }
    if (o + 1 < dstcap)
      dst[o++] = c;
  }
  if (dstcap)
    dst[o] = '\0';
  return o;
}

/* Find "key=" in an application/x-www-form-urlencoded body; copy decoded value.
 */
static bool form_get(const char *body, size_t blen, const char *key, char *out,
                     size_t outcap) {
  size_t klen = strlen(key);
  const char *p = body;
  const char *end = body + blen;
  while (p < end) {
    if ((size_t)(end - p) >= klen && strncmp(p, key, klen) == 0 &&
        p[klen] == '=') {
      const char *vs = p + klen + 1;
      const char *ve = vs;
      while (ve < end && *ve != '&')
        ve++;
      urldecode(vs, (size_t)(ve - vs), out, outcap);
      return true;
    }
    const char *amp = (const char *)memchr(p, '&', (size_t)(end - p));
    if (!amp)
      break;
    p = amp + 1;
  }
  if (outcap)
    out[0] = '\0';
  return false;
}

static bool parse_ipv4(const char *s, uint8_t out[4]) {
  if (!s || !*s)
    return false;
  int a, b, c, d;
  char extra;
  if (sscanf(s, "%d.%d.%d.%d%c", &a, &b, &c, &d, &extra) != 4)
    return false;
  if (a < 0 || a > 255 || b < 0 || b > 255 || c < 0 || c > 255 || d < 0 ||
      d > 255)
    return false;
  out[0] = (uint8_t)a;
  out[1] = (uint8_t)b;
  out[2] = (uint8_t)c;
  out[3] = (uint8_t)d;
  return true;
}

/* Send a full HTTP response on a blocking socket. */
static void send_all(int fd, const char *hdr, const char *body,
                     size_t body_len) {
  send(fd, hdr, strlen(hdr), 0);
  if (body && body_len)
    send(fd, body, body_len, 0);
}

static void serve_page(int fd, int code, const char *status) {
  char hdr[160];
  size_t plen = strlen_P(PROV_PAGE);
  snprintf(hdr, sizeof(hdr),
           "HTTP/1.0 %d %s\r\nContent-Type: text/html; charset=utf-8\r\n"
           "Content-Length: %u\r\nConnection: close\r\n\r\n",
           code, status, (unsigned)plen);
  send(fd, hdr, strlen(hdr), 0);
  /* stream PROGMEM page in chunks */
  char chunk[128];
  size_t i = 0;
  while (i < plen) {
    size_t n = plen - i;
    if (n > sizeof(chunk))
      n = sizeof(chunk);
    memcpy_P(chunk, PROV_PAGE + i, n);
    send(fd, chunk, n, 0);
    i += n;
  }
}

/* Try to connect STA with current creds; returns IP string or empty on failure.
 */
static String sta_connect(const wifi_creds *c, unsigned long timeout_ms) {
  if (c->use_static) {
    IPAddress ip(c->ip[0], c->ip[1], c->ip[2], c->ip[3]);
    IPAddress gw(c->gw[0], c->gw[1], c->gw[2], c->gw[3]);
    IPAddress mask(c->mask[0], c->mask[1], c->mask[2], c->mask[3]);
    WiFi.config(ip, gw, mask, IPAddress(1, 1, 1, 1));
  }
  WiFi.begin(c->ssid, c->pass);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < timeout_ms) {
    delay(200);
  }
  if (WiFi.status() == WL_CONNECTED)
    return WiFi.localIP().toString();
  return String("");
}

static void serve_done(int fd, const String &ssid, const String &ip) {
  char hdr[160];
  size_t a = strlen_P(PROV_PAGE_DONE_PRE);
  size_t b = strlen_P(PROV_PAGE_DONE_SUF);
  size_t d = strlen_P(PROV_PAGE_DONE_END);
  size_t total = a + ssid.length() + b + ip.length() + d;
  snprintf(hdr, sizeof(hdr),
           "HTTP/1.0 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
           "Content-Length: %u\r\nConnection: close\r\n\r\n",
           (unsigned)total);
  send(fd, hdr, strlen(hdr), 0);
  char tmp[200];
  size_t n = a < sizeof(tmp) ? a : sizeof(tmp) - 1;
  memcpy_P(tmp, PROV_PAGE_DONE_PRE, n);
  tmp[n] = 0;
  send(fd, tmp, n, 0);
  send(fd, ssid.c_str(), ssid.length(), 0);
  n = b < sizeof(tmp) ? b : sizeof(tmp) - 1;
  memcpy_P(tmp, PROV_PAGE_DONE_SUF, n);
  tmp[n] = 0;
  send(fd, tmp, n, 0);
  send(fd, ip.c_str(), ip.length(), 0);
  n = d < sizeof(tmp) ? d : sizeof(tmp) - 1;
  memcpy_P(tmp, PROV_PAGE_DONE_END, n);
  tmp[n] = 0;
  send(fd, tmp, n, 0);
}

/* Read the full request (headers + body) into buf with a bounded timeout. */
static int read_request(int fd, char *buf, size_t cap, size_t *out_len) {
  size_t len = 0;
  *out_len = 0;
  unsigned long start = millis();
  while (len < cap - 1) {
    int n = recv(fd, buf + len, cap - 1 - len, 0);
    if (n <= 0)
      break;
    len += (size_t)n;
    buf[len] = '\0';
    char *he = strstr(buf, "\r\n\r\n");
    size_t hdr_bytes = 0;
    if (he)
      hdr_bytes = (size_t)(he - buf) + 4;
    if (he) {
      long cl = 0;
      char *p = strcasestr(buf, "Content-Length:");
      if (p)
        cl = atol(p + 15);
      if (hdr_bytes + (size_t)cl <= len)
        break; /* complete */
    }
    if (millis() - start > 10000)
      break;
  }
  *out_len = len;
  return (int)len;
}

void provision_run(void) {
  Serial.println("[prov] entering PROVISIONING mode");
  Serial.printf("[prov] AP SSID: %s  (OPEN)  http://%s\n", PROV_AP_SSID,
                PROV_AP_IP);

  /* Fresh AP+STA; AP static 192.168.4.1/24, channel 1 */
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP_STA);
  IPAddress apip(192, 168, 4, 1);
  IPAddress apmask(255, 255, 255, 0);
  WiFi.softAPConfig(apip, apip, apmask);
  WiFi.softAP(PROV_AP_SSID, nullptr, 1, 0, 4); /* open, ch1, max 4 clients */
  esp_wifi_set_ps(WIFI_PS_NONE);

  int srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (srv < 0) {
    Serial.println("[prov] socket fail");
    return;
  }
  int one = 1;
  setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  struct sockaddr_in a;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(80);
  a.sin_addr.s_addr = IPADDR_ANY;
  if (bind(srv, (struct sockaddr *)&a, sizeof(a)) < 0) {
    Serial.println("[prov] bind :80 fail");
    close(srv);
    return;
  }
  listen(srv, 2);
  Serial.println("[prov] setup server on :80 - waiting for credentials");

  static char req[4096];
  for (;;) {
    struct sockaddr_in cli;
    socklen_t cl = sizeof(cli);
    int fd = accept(srv, (struct sockaddr *)&cli, &cl);
    if (fd < 0) {
      delay(10);
      continue;
    }
    struct timeval tv = {5, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    size_t rlen = 0;
    read_request(fd, req, sizeof(req), &rlen);

    if (strncmp(req, "GET ", 4) == 0) {
      serve_page(fd, 200, "OK");
      close(fd);
      continue;
    }

    if (strncmp(req, "POST /wifi", 10) == 0) {
      char *body = strstr(req, "\r\n\r\n");
      size_t blen = 0;
      if (body) {
        body += 4;
        blen = rlen - (size_t)(body - req);
      }

      wifi_creds c;
      memset(&c, 0, sizeof(c));
      form_get(body, blen, "ssid", c.ssid, sizeof(c.ssid));
      form_get(body, blen, "pass", c.pass, sizeof(c.pass));
      char tmp[16];
      bool use_static =
          form_get(body, blen, "use_static", tmp, sizeof(tmp)) && tmp[0] == '1';
      c.use_static = use_static;
      if (use_static) {
        char ip[20], gw[20], mask[20];
        form_get(body, blen, "ip", ip, sizeof(ip));
        form_get(body, blen, "gw", gw, sizeof(gw));
        form_get(body, blen, "mask", mask, sizeof(mask));
        if (!parse_ipv4(ip, c.ip) || !parse_ipv4(gw, c.gw) ||
            !parse_ipv4(mask, c.mask)) {
          serve_page(fd, 400, "Bad Request");
          close(fd);
          continue;
        }
      }

      /* Validate lengths (trimmed by form_get into fixed buffers). */
      if (c.ssid[0] == '\0' || strlen(c.ssid) > WIFI_CREDS_MAX_SSID ||
          strlen(c.pass) > WIFI_CREDS_MAX_PASS) {
        serve_page(fd, 400, "Bad Request");
        close(fd);
        continue;
      }

      /* Optional upload token: blank = keep current/generated. */
      char tokfield[128];
      if (form_get(body, blen, "token", tokfield, sizeof(tokfield)) &&
          tokfield[0] != '\0') {
        if (!upload_token_set(tokfield)) {
          serve_page(fd, 400, "Bad Request");
          close(fd);
          continue;
        }
        Serial.println("[prov] upload token updated");
      }

      Serial.printf("[prov] got SSID '%s' (%s), connecting...\n", c.ssid,
                    c.use_static ? "static" : "DHCP");
      String ip = sta_connect(&c, 20000);
      if (ip.length() == 0) {
        Serial.println("[prov] connect FAILED - re-showing form");
        serve_page(fd, 502, "Bad Gateway");
        close(fd);
        /* stop the failed STA attempt, keep AP up for retry */
        WiFi.disconnect(false, false);
        continue;
      }

      Serial.printf("[prov] connected! IP=%s - saving to NVS\n", ip.c_str());
      wifi_creds_save(&c);
      serve_done(fd, String(c.ssid), ip);
      close(fd);
      close(srv);
      {
        char ev[64];
        snprintf(ev, sizeof(ev), "prov_done ip=%s", ip.c_str());
        serial_emit_event(ev);
      }
      Serial.println("[prov] done - rebooting into normal mode");
      delay(800); /* let the response flush */
      ESP.restart();
    }

    /* Unknown request */
    const char *nf = "HTTP/1.0 404 Not Found\r\nContent-Length: 10\r\n"
                     "Connection: close\r\n\r\nnot found\n";
    send(fd, nf, strlen(nf), 0);
    close(fd);
  }
}
