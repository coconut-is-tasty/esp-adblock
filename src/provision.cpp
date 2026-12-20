/* provision.cpp - open soft-AP + non-blocking :80 setup server.
 *
 * Provisioning used to be a blocking function: once entered, the serial loop,
 * DNS, TCP and admin server never ran (fresh boards looked dead and native-USB
 * consoles re-enumerated into a reboot loop). It is now a state machine polled
 * from the main loop; the rest of the firmware runs normally on the AP.
 */
#include "provision.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>

#include "serial_cmd.h"
#include "upload_token.h"
#include "wifi_creds.h"

#include "mdns_adv.h"

#include <errno.h>
#include <fcntl.h>
#include <lwip/inet.h>
#include <lwip/sockets.h>

#include <stdlib.h>
#include <string.h>

#define PROV_AP_SSID "esp-adblock-setup"
#define PROV_AP_IP "192.168.4.1"
#define PROV_AP_MASK "255.255.255.0"

#define PROV_REQ_TIMEOUT_MS 5000UL  /* drop a silent :80 client */
#define PROV_SEND_TIMEOUT_MS 5000UL /* drop a stalled response */
#define PROV_SWITCH_DELAY_MS 300UL  /* let the saved page flush before AP off */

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

/* ---- Non-blocking setup server ---- */

typedef enum {
  PROV_SOCK_IDLE = 0,
  PROV_SOCK_READ,
  PROV_SOCK_SEND,
} prov_sock_state;

static int s_srv = -1;
static int s_fd = -1;
static prov_sock_state s_state = PROV_SOCK_IDLE;
static bool s_active = false;
static char s_req[4096];
static size_t s_req_len = 0;
static char s_resp[3072];
static size_t s_resp_len = 0;
static size_t s_resp_off = 0;
static unsigned long s_started = 0;
static bool s_switch_pending = false;
static unsigned long s_switch_at = 0;

static void set_nonblock(int fd) {
  int fl = fcntl(fd, F_GETFL, 0);
  if (fl >= 0)
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static void html_escape(const char *in, char *out, size_t cap) {
  size_t o = 0;
  for (const char *p = in; p && *p && o + 1 < cap; p++) {
    const char *rep = NULL;
    switch (*p) {
    case '&': rep = "&amp;"; break;
    case '<': rep = "&lt;"; break;
    case '>': rep = "&gt;"; break;
    case '"': rep = "&quot;"; break;
    default: break;
    }
    if (rep) {
      size_t n = strlen(rep);
      if (o + n >= cap)
        break;
      memcpy(out + o, rep, n);
      o += n;
    } else {
      out[o++] = *p;
    }
  }
  out[o] = '\0';
}

static void resp_page(int code, const char *status) {
  size_t plen = strlen_P(PROV_PAGE);
  int n = snprintf(s_resp, sizeof(s_resp),
                   "HTTP/1.0 %d %s\r\nContent-Type: text/html; charset=utf-8\r\n"
                   "Content-Length: %u\r\nConnection: close\r\n\r\n",
                   code, status, (unsigned)plen);
  size_t h = (n > 0) ? (size_t)n : 0;
  if (h + plen > sizeof(s_resp))
    plen = sizeof(s_resp) - h;
  memcpy_P(s_resp + h, PROV_PAGE, plen);
  s_resp_len = h + plen;
  s_resp_off = 0;
  s_state = PROV_SOCK_SEND;
}

static void resp_saved(const char *ssid) {
  char esc[3 * WIFI_CREDS_MAX_SSID + 1];
  html_escape(ssid, esc, sizeof(esc));
  char body[768];
  int bl = snprintf(
      body, sizeof(body),
      "<!doctype html><html><head><meta charset=\"utf-8\">"
      "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
      "<title>Saved</title></head><body style=\"font-family:system-ui,"
      "sans-serif;max-width:420px;margin:2em auto;padding:0 1em\">"
      "<h1>&#10004; Saved</h1><p>esp-adblock is connecting to <b>%s</b>.</p>"
      "<p>The setup network is shutting down &mdash; reconnect to your normal "
      "Wi-Fi.</p><p>If the connection fails, hold BOOT at reset to provision "
      "again.</p></body></html>",
      esc);
  if (bl < 0)
    bl = 0;
  int n = snprintf(s_resp, sizeof(s_resp),
                   "HTTP/1.0 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
                   "Content-Length: %u\r\nConnection: close\r\n\r\n",
                   (unsigned)bl);
  size_t h = (n > 0) ? (size_t)n : 0;
  size_t take = (size_t)bl;
  if (h + take > sizeof(s_resp))
    take = sizeof(s_resp) - h;
  memcpy(s_resp + h, body, take);
  s_resp_len = h + take;
  s_resp_off = 0;
  s_state = PROV_SOCK_SEND;
}

static void resp_not_found(void) {
  static const char nf[] = "HTTP/1.0 404 Not Found\r\nContent-Length: 10\r\n"
                           "Connection: close\r\n\r\nnot found\n";
  memcpy(s_resp, nf, sizeof(nf) - 1);
  s_resp_len = sizeof(nf) - 1;
  s_resp_off = 0;
  s_state = PROV_SOCK_SEND;
}

static void close_client(void) {
  if (s_fd >= 0)
    close(s_fd);
  s_fd = -1;
  s_state = PROV_SOCK_IDLE;
  s_req_len = 0;
  s_resp_len = s_resp_off = 0;
  if (s_switch_pending)
    s_switch_at = millis() + PROV_SWITCH_DELAY_MS;
}

/* Handle one complete request already in s_req (NUL terminated). */
static void handle_request(void) {
  if (strncmp(s_req, "GET ", 4) == 0) {
    resp_page(200, "OK");
    return;
  }

  if (strncmp(s_req, "POST /wifi", 10) == 0) {
    char *body = strstr(s_req, "\r\n\r\n");
    if (!body) {
      resp_page(400, "Bad Request");
      return;
    }
    body += 4;
    size_t blen = s_req_len - (size_t)(body - s_req);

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
        resp_page(400, "Bad Request");
        return;
      }
    }

    if (c.ssid[0] == '\0' || strlen(c.ssid) > WIFI_CREDS_MAX_SSID ||
        strlen(c.pass) > WIFI_CREDS_MAX_PASS) {
      resp_page(400, "Bad Request");
      return;
    }

    /* Optional upload token: blank = keep current/generated. */
    char tokfield[128];
    if (form_get(body, blen, "token", tokfield, sizeof(tokfield)) &&
        tokfield[0] != '\0') {
      if (!upload_token_set(tokfield)) {
        resp_page(400, "Bad Request");
        return;
      }
      Serial.println("[prov] upload token updated");
    }

    if (!wifi_creds_save(&c)) {
      resp_page(500, "Internal Server Error");
      return;
    }
    Serial.printf("[prov] got SSID '%s' (%s), saved to NVS\n", c.ssid,
                  c.use_static ? "static" : "DHCP");
    resp_saved(c.ssid);
    /* Ask the main loop to leave provisioning once the page is flushed. */
    s_switch_pending = true;
    return;
  }

  resp_not_found();
}

/* True once headers (and the declared body) are fully buffered. */
static bool request_complete(void) {
  char *he = strstr(s_req, "\r\n\r\n");
  if (!he)
    return false;
  size_t hdr_bytes = (size_t)(he - s_req) + 4;
  long cl = 0;
  char *p = strcasestr(s_req, "Content-Length:");
  if (p)
    cl = atol(p + 15);
  if (cl < 0)
    cl = 0;
  return hdr_bytes + (size_t)cl <= s_req_len;
}

static void poll_accept(void) {
  struct sockaddr_in cli;
  socklen_t cl = sizeof(cli);
  int fd = accept(s_srv, (struct sockaddr *)&cli, &cl);
  if (fd < 0)
    return;
  set_nonblock(fd);
  s_fd = fd;
  s_state = PROV_SOCK_READ;
  s_req_len = 0;
  s_started = millis();
}

static void poll_read(void) {
  if (s_req_len + 1 >= sizeof(s_req)) {
    close_client();
    return;
  }
  int n = recv(s_fd, s_req + s_req_len, sizeof(s_req) - 1 - s_req_len,
               MSG_DONTWAIT);
  if (n > 0) {
    s_req_len += (size_t)n;
    s_req[s_req_len] = '\0';
    if (request_complete())
      handle_request();
    return;
  }
  if (n == 0) {
    if (s_req_len > 0)
      handle_request();
    else
      close_client();
    return;
  }
  if (errno == EAGAIN || errno == EWOULDBLOCK) {
    if (millis() - s_started > PROV_REQ_TIMEOUT_MS)
      close_client();
    return;
  }
  close_client();
}

static void poll_send(void) {
  if (s_resp_off >= s_resp_len) {
    close_client();
    return;
  }
  int n = send(s_fd, s_resp + s_resp_off, s_resp_len - s_resp_off,
               MSG_DONTWAIT);
  if (n > 0) {
    s_resp_off += (size_t)n;
    if (s_resp_off >= s_resp_len)
      close_client();
    return;
  }
  if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
    if (millis() - s_started > PROV_SEND_TIMEOUT_MS)
      close_client();
    return;
  }
  close_client();
}

void provision_start(void) {
  if (s_active)
    return;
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

  s_srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s_srv < 0) {
    Serial.println("[prov] socket fail");
    return;
  }
  int one = 1;
  setsockopt(s_srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  struct sockaddr_in a;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(80);
  a.sin_addr.s_addr = IPADDR_ANY;
  if (bind(s_srv, (struct sockaddr *)&a, sizeof(a)) < 0) {
    Serial.println("[prov] bind :80 fail");
    close(s_srv);
    s_srv = -1;
    return;
  }
  listen(s_srv, 2);
  set_nonblock(s_srv);
  s_active = true;
  Serial.println("[prov] setup server on :80 - waiting for credentials");
  mdns_adv_start(); /* advertise <hostname>.local on the setup AP as well */
}

void provision_poll(void) {
  if (!s_active)
    return;

  if (s_switch_pending && s_state == PROV_SOCK_IDLE &&
      (long)(millis() - s_switch_at) >= 0) {
    s_switch_pending = false;
    Serial.println("[prov] saved via web portal - requesting station mode");
    serial_request_reconnect();
  }

  if (s_state == PROV_SOCK_IDLE)
    poll_accept();
  else if (s_state == PROV_SOCK_READ)
    poll_read();
  else
    poll_send();
}

bool provision_active(void) { return s_active; }

void provision_stop(void) {
  if (s_fd >= 0) {
    close(s_fd);
    s_fd = -1;
  }
  if (s_srv >= 0) {
    close(s_srv);
    s_srv = -1;
  }
  s_state = PROV_SOCK_IDLE;
  s_req_len = 0;
  s_resp_len = s_resp_off = 0;
  s_switch_pending = false;
  if (s_active) {
    WiFi.softAPdisconnect(true);
    s_active = false;
    Serial.println("[prov] setup network stopped");
  }
}
