/* admin_http.cpp - GET /stats and token-authenticated POST /upload on :8080.
 *
 * M8c: /upload is header-first streaming. Only the 16-byte ESPH header is
 * buffered before validation; the body is streamed through a 4 KB staging
 * buffer in blocklist_store.cpp. Peak upload RAM is a few KB, independent of
 * the blocklist size (standard 1.78 MB / max 2.83 MB), so no-PSRAM boards can
 * upload the standard tier without a full-body allocation.
 */
#include "admin_http.h"

#include <lwip/inet.h>
#include <lwip/sockets.h>

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_task_wdt.h>

#include "blocklist_lookup.h"
#include "blocklist_store.h"
#include "board_config.h"
#include "dns_server.h"
#include "flash_upload.h"
#include "secrets.h"
#include "upload_token.h"
#include "wifi_creds.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>

#define HTTP_PORT 8080
#define HTTP_REQ_MAX 1024
#define HTTP_IDLE_MS 8000
#define HTTP_UPLOAD_TIMEOUT_MS 30000 /* inactivity timeout while streaming a swap */

typedef enum { HS_IDLE = 0, HS_REQ, HS_REPLY } http_state;

static int s_listen = -1;
static int s_fd = -1;
static http_state s_state = HS_IDLE;
static char s_req[HTTP_REQ_MAX];
static size_t s_req_len = 0;
static uint8_t s_rx[FU_STREAM_CHUNK];
static char s_out[512];
static size_t s_out_len = 0, s_out_off = 0;
static uint32_t s_start = 0;
static bool s_auth_ok = false;
static bool s_reset_pending = false;

static void set_nonblock(int fd) {
  int fl = fcntl(fd, F_GETFL, 0);
  if (fl >= 0)
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static void conn_reset(void) {
  if (s_fd >= 0)
    close(s_fd);
  s_fd = -1;
  s_state = HS_IDLE;
  s_req_len = 0;
  s_out_len = s_out_off = 0;
  s_auth_ok = false;
}

int admin_http_init(void) {
  s_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s_listen < 0) {
    Serial.printf("[http] socket failed: %d\n", errno);
    return -1;
  }
  int one = 1;
  setsockopt(s_listen, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  struct sockaddr_in a;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(HTTP_PORT);
  a.sin_addr.s_addr = IPADDR_ANY;
  if (bind(s_listen, (struct sockaddr *)&a, sizeof(a)) < 0) {
    Serial.printf("[http] bind :%d failed: %d\n", HTTP_PORT, errno);
    close(s_listen);
    s_listen = -1;
    return -1;
  }
  listen(s_listen, 2);
  set_nonblock(s_listen);
  Serial.printf("[http] admin server on :%d (/stats, /upload)\n", HTTP_PORT);
  return 0;
}

int admin_http_fdset(fd_set *rfds, fd_set *wfds) {
  int maxfd = -1;
  if (s_listen >= 0) {
    FD_SET(s_listen, rfds);
    maxfd = s_listen;
  }
  if (s_state == HS_REQ && s_fd >= 0) {
    FD_SET(s_fd, rfds);
    if (s_fd > maxfd)
      maxfd = s_fd;
  }
  if (s_state == HS_REPLY && s_fd >= 0) {
    FD_SET(s_fd, wfds);
    if (s_fd > maxfd)
      maxfd = s_fd;
  }
  return maxfd + 1;
}

static void reply_str(int code, const char *status, const char *content_type,
                      const char *body) {
  int n =
      snprintf(s_out, sizeof(s_out),
               "HTTP/1.0 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
               "Connection: close\r\n\r\n%s",
               code, status, content_type, strlen(body), body);
  s_out_len = (n > 0) ? (size_t)n : 0;
  s_out_off = 0;
  s_start = millis(); /* a blocking upload may have taken a long time */
  s_state = HS_REPLY;
}

static void build_stats(void) {
  dns_stats st;
  dns_server_stats(&st);
  char json[400];
  snprintf(
      json, sizeof(json),
      "{\"queries\":%u,\"blocked\":%u,\"forwarded\":%u,\"forwarded_ok\":%u,"
      "\"cached\":%u,\"errors\":%u,\"blocklist\":%u,"
      "\"heap_free\":%u,\"psram_free\":%u,\"psram_total\":%u,\"uptime_ms\":%u}"
      "\n",
      (unsigned)st.queries, (unsigned)st.blocked, (unsigned)st.forwarded,
      (unsigned)st.forwarded_ok, (unsigned)st.cached, (unsigned)st.errors,
      (unsigned)blocklist_store_count(), (unsigned)ESP.getFreeHeap(),
      (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
      (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM),
      (unsigned)millis());
  reply_str(200, "OK", "application/json", json);
}

/* Case-insensitive prefix compare (header names are ASCII). */
static bool ci_prefix(const char *s, const char *prefix) {
  while (*prefix) {
    char a = *s++;
    char b = *prefix++;
    if (a >= 'A' && a <= 'Z')
      a = (char)(a + 32);
    if (b >= 'A' && b <= 'Z')
      b = (char)(b + 32);
    if (a != b)
      return false;
  }
  return true;
}

/* Locate a header value in the request block, case-insensitively. Returns a
 * pointer just after the ':' (leading spaces/tabs skipped), not NUL-terminated
 * at the line end. */
static const char *find_header(const char *req, const char *name) {
  size_t nlen = strlen(name);
  const char *p = req;
  while (p && *p) {
    const char *eol = strchr(p, '\n');
    if (!eol)
      break;
    size_t linelen = (size_t)(eol - p);
    if (linelen > 0 && p[linelen - 1] == '\r')
      linelen--;
    if (linelen > nlen && p[nlen] == ':' && ci_prefix(p, name)) {
      const char *v = p + nlen + 1;
      while (*v == ' ' || *v == '\t')
        v++;
      return v;
    }
    p = eol + 1;
  }
  return NULL;
}

static bool value_contains_ci(const char *v, const char *needle) {
  if (!v || !needle)
    return false;
  size_t nlen = strlen(needle);
  if (nlen == 0)
    return false;
  for (const char *p = v; *p && *p != '\r' && *p != '\n'; p++) {
    size_t i = 0;
    while (i < nlen && p[i] && p[i] != '\r' && p[i] != '\n') {
      char a = p[i];
      char b = needle[i];
      if (a >= 'A' && a <= 'Z')
        a = (char)(a + 32);
      if (b >= 'A' && b <= 'Z')
        b = (char)(b + 32);
      if (a != b)
        break;
      i++;
    }
    if (i == nlen)
      return true;
  }
  return false;
}

/* Parse an unsigned decimal header value; rejects empty/negative/overflow. */
static bool parse_u32_value(const char *p, uint32_t *out) {
  if (!p || *p < '0' || *p > '9')
    return false;
  uint64_t v = 0;
  while (*p >= '0' && *p <= '9') {
    v = v * 10u + (uint64_t)(*p - '0');
    if (v > 0xFFFFFFFFull)
      return false;
    p++;
  }
  while (*p == ' ' || *p == '\t')
    p++;
  if (*p != '\r' && *p != '\n' && *p != '\0')
    return false;
  *out = (uint32_t)v;
  return true;
}

/* Format an unsigned byte count with comma thousands separators. */
static void fmt_bytes(char *out, size_t cap, uint32_t v) {
  char raw[16];
  snprintf(raw, sizeof(raw), "%u", (unsigned)v);
  size_t len = strlen(raw);
  size_t commas = (len > 0) ? (len - 1) / 3 : 0;
  if (cap == 0)
    return;
  if (len + commas + 1 > cap) {
    snprintf(out, cap, "%s", raw);
    return;
  }
  size_t j = 0;
  for (size_t i = 0; i < len; i++) {
    out[j++] = raw[i];
    size_t rem = len - i - 1;
    if (rem > 0 && rem % 3 == 0)
      out[j++] = ',';
  }
  out[j] = '\0';
}

/* Returns 1 if the request headers contain a matching X-Blocklist-Token. */
static int check_token(const char *req) {
  const char *h = find_header(req, "X-Blocklist-Token");
  if (!h)
    return 0;
  const char *end = h;
  while (*end && *end != '\r' && *end != '\n')
    end++;
  /* Authenticate against the per-device NVS token (compile-time default only
   * as a last-resort fallback if NVS is empty). */
  return upload_token_matches(h, (size_t)(end - h));
}

/* Wait for readable data with a 1 s select() tick so the task watchdog is fed
 * even while a slow client is sending. Returns recv() bytes (>0), 0 on peer
 * close, -1 on socket error, -2 on inactivity timeout. */
static int upload_recv_wait(int fd, uint8_t *buf, size_t cap,
                            uint32_t timeout_ms) {
  uint32_t start = millis();
  for (;;) {
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(fd, &rf);
    struct timeval tv;
    tv.tv_sec = 1;
    tv.tv_usec = 0;
    int rc = select(fd + 1, &rf, NULL, NULL, &tv);
    if (rc < 0) {
      if (errno == EINTR)
        continue;
      return -1;
    }
    if (rc == 0) {
      esp_task_wdt_reset();
      if ((uint32_t)(millis() - start) >= timeout_ms)
        return -2;
      continue;
    }
    ssize_t n = recv(fd, buf, cap, 0);
    if (n > 0)
      return (int)n;
    if (n == 0)
      return 0;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
      esp_task_wdt_reset();
      if ((uint32_t)(millis() - start) >= timeout_ms)
        return -2;
      continue;
    }
    return -1;
  }
}

static void reply_bad_header(fu_result r) {
  const char *msg = "invalid blocklist header\n";
  switch (r) {
  case FU_ERR_BAD_MAGIC:
    msg = "bad magic: expected ESPH\n";
    break;
  case FU_ERR_BAD_VERSION:
    msg = "unsupported blocklist version (expected 1)\n";
    break;
  case FU_ERR_ZERO_COUNT:
    msg = "blocklist count is zero\n";
    break;
  case FU_ERR_COUNT_MISMATCH:
    msg = "header count does not match Content-Length\n";
    break;
  case FU_ERR_OVER_CAPACITY:
    msg = "header count exceeds this board's blocks region\n";
    break;
  case FU_ERR_TOO_SHORT:
    msg = "Content-Length shorter than 16-byte header\n";
    break;
  case FU_ERR_TOO_BIG:
    msg = "Content-Length exceeds this board's blocks region\n";
    break;
  default:
    break;
  }
  reply_str(400, "Bad Request", "text/plain", msg);
}

/* Header-first streaming upload. `pre` points at body bytes that arrived in
 * the same TCP read as the HTTP headers (may be empty); they are in s_req and
 * remain valid while this function runs. */
static void handle_upload(uint32_t content_len, const uint8_t *pre,
                          size_t pre_len) {
  uint8_t hdr[FU_HEADER_SIZE];
  size_t hdr_got = 0;
  if (pre_len) {
    size_t take = (pre_len < FU_HEADER_SIZE) ? pre_len : FU_HEADER_SIZE;
    memcpy(hdr, pre, take);
    hdr_got = take;
    pre += take;
    pre_len -= take;
  }

  /* Step 1: read ONLY the first 16 bytes. No flash access before validation. */
  while (hdr_got < FU_HEADER_SIZE) {
    int n = upload_recv_wait(s_fd, hdr + hdr_got, FU_HEADER_SIZE - hdr_got,
                             HTTP_UPLOAD_TIMEOUT_MS);
    if (n <= 0) {
      reply_str(400, "Bad Request", "text/plain",
                n == 0 ? "connection closed before 16-byte header\n"
                       : "timed out reading 16-byte header\n");
      return;
    }
    hdr_got += (size_t)n;
  }

  uint32_t body_cap = content_len - FU_HEADER_SIZE;
  if (pre_len > body_cap)
    pre_len = body_cap;

  /* Step 2: validate header before any erase. */
  fu_header fh;
  fu_result vr = flash_upload_header(hdr, content_len,
                                     blocklist_store_capacity(), &fh);
  if (vr != FU_OK) {
    Serial.printf("[http] /upload header rejected: %d\n", (int)vr);
    reply_bad_header(vr);
    return;
  }

  /* Step 3: mutex + munmap + erase only the needed sectors. */
  uint32_t erase_bytes = 0;
  int r = blocklist_store_upload_begin(content_len, fh.count, &erase_bytes);
  if (r != 0) {
    Serial.printf("[http] /upload begin failed: %d\n", r);
    reply_str(500, "Internal Server Error", "text/plain",
              r == -3 ? "blocks partition not found\n"
                      : "could not erase the blocklist partition\n");
    return;
  }

  /* Step 4: stream header + pre-read bytes + socket chunks to flash. */
  uint32_t remaining = content_len;
  r = blocklist_store_upload_write(hdr, FU_HEADER_SIZE);
  if (r == 0)
    remaining -= FU_HEADER_SIZE;
  if (r == 0 && pre_len > 0) {
    r = blocklist_store_upload_write(pre, pre_len);
    if (r == 0)
      remaining -= (uint32_t)pre_len;
  }
  while (r == 0 && remaining > 0) {
    size_t want = (remaining < sizeof(s_rx)) ? (size_t)remaining : sizeof(s_rx);
    int n = upload_recv_wait(s_fd, s_rx, want, HTTP_UPLOAD_TIMEOUT_MS);
    if (n <= 0) {
      Serial.printf("[http] /upload read failed: %d (remaining %u)\n", n,
                    (unsigned)remaining);
      r = (n == 0) ? -10 : -11;
      break;
    }
    r = blocklist_store_upload_write(s_rx, (size_t)n);
    if (r == 0)
      remaining -= (uint32_t)n;
  }
  if (r != 0) {
    blocklist_store_upload_abort();
    reply_str(500, "Internal Server Error", "text/plain",
              "upload interrupted; partial blocklist invalidated\n");
    return;
  }

  /* Step 5: flush tail, re-mmap, assert count, release mutex. */
  uint32_t domains = 0;
  r = blocklist_store_upload_finish(&domains);
  if (r != 0) {
    Serial.printf("[http] /upload finish failed: %d\n", r);
    reply_str(500, "Internal Server Error", "text/plain",
              "flash validation failed; partial blocklist invalidated\n");
    return;
  }

  char msg[64];
  snprintf(msg, sizeof(msg), "{\"ok\":true,\"domains\":%u}\n",
           (unsigned)domains);
  reply_str(200, "OK", "application/json", msg);
  Serial.printf("[http] /upload OK: %u domains (%u B, erased %u B)\n",
                (unsigned)domains, (unsigned)content_len,
                (unsigned)erase_bytes);
}

static void parse_request_line(void) {
  s_req[s_req_len] = '\0';
  char *hdr_end = strstr(s_req, "\r\n\r\n");
  size_t hdr_term = 4;
  if (!hdr_end) {
    hdr_end = strstr(s_req, "\n\n");
    hdr_term = 2;
  }
  if (!hdr_end) {
    reply_str(400, "Bad Request", "text/plain", "incomplete HTTP headers\n");
    return;
  }

  bool is_upload = (strncmp(s_req, "POST /upload", 12) == 0);
  bool is_stats = (strncmp(s_req, "GET /stats", 10) == 0);
  bool is_reset = (strncmp(s_req, "GET /reset-wifi", 15) == 0);

  if (is_reset) {
    Serial.println("[http] /reset-wifi -> clearing creds, rebooting to provisioning");
    reply_str(200, "OK", "text/plain",
              "Wi-Fi credentials cleared. Rebooting into setup mode...\n");
    s_reset_pending = true;
    return;
  }

  if (!is_upload && !is_stats) {
    reply_str(404, "Not Found", "text/plain", "not found\n");
    return;
  }

  if (is_stats) {
    build_stats();
    return;
  }

  /* upload: auth (unchanged), transfer-encoding, Content-Length, limit */
  s_auth_ok = check_token(s_req);
  if (!s_auth_ok) {
    reply_str(401, "Unauthorized", "text/plain", "bad token\n");
    return;
  }

  const char *te = find_header(s_req, "Transfer-Encoding");
  if (te && value_contains_ci(te, "chunked")) {
    reply_str(411, "Length Required", "text/plain",
              "chunked transfer-encoding not supported; send Content-Length\n");
    return;
  }

  const char *clv = find_header(s_req, "Content-Length");
  if (!clv) {
    reply_str(411, "Length Required", "text/plain",
              "Content-Length required\n");
    return;
  }
  uint32_t content_len = 0;
  if (!parse_u32_value(clv, &content_len)) {
    reply_str(400, "Bad Request", "text/plain", "bad Content-Length\n");
    return;
  }

  uint32_t limit = blocklist_store_capacity();
  if (limit == 0)
    limit = board_blocks_bytes();
  char lim[24], got[24];
  fmt_bytes(lim, sizeof(lim), limit);
  fmt_bytes(got, sizeof(got), content_len);

  if (content_len == 0) {
    char msg[128];
    snprintf(msg, sizeof(msg),
             "empty blocklist upload; this board's blocks region limit is %s B\n",
             lim);
    reply_str(413, "Payload Too Large", "text/plain", msg);
    return;
  }
  if (content_len > limit) {
    char msg[192];
    snprintf(msg, sizeof(msg),
             "blocklist exceeds this board's blocks region limit of %s B "
             "(got %s B); use the standard tier or an 8 MB board\n",
             lim, got);
    reply_str(413, "Payload Too Large", "text/plain", msg);
    return;
  }
  if (content_len < FU_HEADER_SIZE) {
    reply_str(400, "Bad Request", "text/plain",
              "Content-Length shorter than 16-byte header\n");
    return;
  }

  size_t hdr_bytes = (size_t)(hdr_end - s_req) + hdr_term;
  size_t avail = (s_req_len > hdr_bytes) ? (s_req_len - hdr_bytes) : 0;
  handle_upload(content_len, (const uint8_t *)(s_req + hdr_bytes), avail);
}

static void do_read(void) {
  if (s_state != HS_REQ)
    return;
  ssize_t n = recv(s_fd, s_req + s_req_len, sizeof(s_req) - 1 - s_req_len, 0);
  if (n <= 0) {
    conn_reset();
    return;
  }
  s_req_len += (size_t)n;
  s_req[s_req_len] = '\0';
  if (strstr(s_req, "\r\n\r\n") || strstr(s_req, "\n\n")) {
    parse_request_line();
    return;
  }
  if (s_req_len >= sizeof(s_req) - 1) {
    reply_str(431, "Request Header Fields Too Large", "text/plain",
              "request headers too large\n");
  }
}

static void do_write(void) {
  if (s_state != HS_REPLY || s_out_off >= s_out_len) {
    conn_reset();
    return;
  }
  ssize_t n = send(s_fd, s_out + s_out_off, s_out_len - s_out_off, 0);
  if (n <= 0) {
    conn_reset();
    return;
  }
  s_out_off += (size_t)n;
  if (s_out_off >= s_out_len)
    conn_reset();
}

void admin_http_poll(fd_set *rfds, fd_set *wfds) {
  if (s_listen >= 0 && FD_ISSET(s_listen, rfds)) {
    if (s_state == HS_IDLE) {
      struct sockaddr_in cli;
      socklen_t cl = sizeof(cli);
      int fd = accept(s_listen, (struct sockaddr *)&cli, &cl);
      if (fd >= 0) {
        s_fd = fd;
        set_nonblock(fd);
        s_state = HS_REQ;
        s_req_len = 0;
        s_start = millis();
      }
    } else {
      /* busy: drain one accept to avoid backlog */
      struct sockaddr_in cli;
      socklen_t cl = sizeof(cli);
      int fd = accept(s_listen, (struct sockaddr *)&cli, &cl);
      if (fd >= 0)
        close(fd);
    }
    return;
  }
  if (s_fd < 0)
    return;
  if ((uint32_t)(millis() - s_start) > HTTP_IDLE_MS) {
    conn_reset();
    return;
  }

  if (s_state == HS_REQ && FD_ISSET(s_fd, rfds))
    do_read();
  if (s_fd >= 0 && s_state == HS_REPLY && FD_ISSET(s_fd, wfds))
    do_write();

  /* After the /reset-wifi reply has flushed (connection closed), clear creds
   * and reboot into provisioning. Done here (not inside the handler) so the
   * HTTP response actually reaches the browser first. */
  if (s_reset_pending && s_fd < 0) {
    s_reset_pending = false;
    wifi_creds_clear();
    delay(200);
    ESP.restart();
  }
}
