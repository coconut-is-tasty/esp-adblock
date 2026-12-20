/* tcp_relay.cpp - non-blocking TCP:53 relay (DoH pool or plain upstream),
 * bounded connections. */
#include "tcp_relay.h"

#include <lwip/inet.h>
#include <lwip/sockets.h>

#include <Arduino.h>

#include <fcntl.h>
#include <string.h>

#include "doh.h"

#ifndef ESPHOLE_UPSTREAM_IP
#define ESPHOLE_UPSTREAM_IP "1.1.1.1"
#endif
#define TCP_MAX_CONN 4
#define TCP_MAX_MSG 2048 /* max DNS-over-TCP message (2-byte len prefix) */
#define TCP_IDLE_MS 5000
#define TCP_DOH_WAIT_MS 16000

typedef enum {
  CONN_FREE = 0,
  CONN_READING,    /* reading length-prefixed query from client */
  CONN_DOH_WAIT,   /* complete query submitted to DoH pool */
  CONN_CONNECTING, /* connecting to plain upstream TCP:53 */
  CONN_RELAY,      /* plain upstream send/recv */
  CONN_SENDING,    /* flushing length-prefixed response to client */
} conn_state;

typedef struct {
  int client_fd; /* fd toward the client */
  int up_fd;     /* fd toward plain upstream (TCP) */
  conn_state state;
  uint8_t c2u[TCP_MAX_MSG]; /* client -> upstream (len-prefixed) */
  size_t c2u_len, c2u_off;
  uint8_t u2c[TCP_MAX_MSG]; /* upstream -> client (len-prefixed) */
  size_t u2c_len, u2c_off;
  uint32_t start_ms;    /* state entry timestamp */
  uint32_t doh_token;
} tcp_conn;

static int s_listen = -1;
static tcp_conn s_conns[TCP_MAX_CONN];
static struct sockaddr_in s_upstream;
static uint32_t s_next_doh_token = 1;

static void set_nonblock(int fd) {
  int fl = fcntl(fd, F_GETFL, 0);
  if (fl >= 0)
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static void conn_close(tcp_conn *c) {
  if (c->client_fd >= 0) {
    close(c->client_fd);
  }
  if (c->up_fd >= 0) {
    close(c->up_fd);
  }
  c->client_fd = -1;
  c->up_fd = -1;
  c->state = CONN_FREE;
  c->c2u_len = c->c2u_off = 0;
  c->u2c_len = c->u2c_off = 0;
  c->doh_token = 0;
}

int tcp_relay_init(void) {
  for (int i = 0; i < TCP_MAX_CONN; i++) {
    memset(&s_conns[i], 0, sizeof(s_conns[i]));
    s_conns[i].client_fd = -1;
    s_conns[i].up_fd = -1;
    s_conns[i].state = CONN_FREE;
  }

  s_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s_listen < 0) {
    Serial.printf("[tcp] socket failed: %d\n", errno);
    return -1;
  }
  int one = 1;
  setsockopt(s_listen, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

  struct sockaddr_in a;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(53);
  a.sin_addr.s_addr = IPADDR_ANY;
  if (bind(s_listen, (struct sockaddr *)&a, sizeof(a)) < 0) {
    Serial.printf("[tcp] bind :53 failed: %d\n", errno);
    close(s_listen);
    s_listen = -1;
    return -1;
  }
  if (listen(s_listen, TCP_MAX_CONN) < 0) {
    Serial.printf("[tcp] listen failed: %d\n", errno);
    close(s_listen);
    s_listen = -1;
    return -1;
  }
  set_nonblock(s_listen);

  memset(&s_upstream, 0, sizeof(s_upstream));
  s_upstream.sin_family = AF_INET;
  s_upstream.sin_port = htons(53);
  inet_pton(AF_INET, ESPHOLE_UPSTREAM_IP, &s_upstream.sin_addr);

  Serial.println("[tcp] TCP :53 relay listening");
  return 0;
}

int tcp_relay_fdset(fd_set *rfds, fd_set *wfds) {
  int maxfd = -1;
  if (s_listen >= 0) {
    FD_SET(s_listen, rfds);
    maxfd = s_listen;
  }
  for (int i = 0; i < TCP_MAX_CONN; i++) {
    tcp_conn *c = &s_conns[i];
    if (c->state == CONN_FREE)
      continue;
    switch (c->state) {
    case CONN_READING:
      if (c->client_fd >= 0) {
        FD_SET(c->client_fd, rfds);
        if (c->client_fd > maxfd)
          maxfd = c->client_fd;
      }
      break;
    case CONN_DOH_WAIT:
      break; /* completion arrives via doh_poll() */
    case CONN_CONNECTING:
      if (c->up_fd >= 0) {
        FD_SET(c->up_fd, rfds);
        FD_SET(c->up_fd, wfds);
        if (c->up_fd > maxfd)
          maxfd = c->up_fd;
      }
      break;
    case CONN_RELAY:
      if (c->up_fd >= 0) {
        FD_SET(c->up_fd, rfds);
        if (c->c2u_off < c->c2u_len)
          FD_SET(c->up_fd, wfds);
        if (c->up_fd > maxfd)
          maxfd = c->up_fd;
      }
      break;
    case CONN_SENDING:
      if (c->client_fd >= 0) {
        FD_SET(c->client_fd, wfds);
        if (c->client_fd > maxfd)
          maxfd = c->client_fd;
      }
      break;
    default:
      break;
    }
  }
  return maxfd + 1;
}

static void accept_client(void) {
  struct sockaddr_in cli;
  socklen_t cl = sizeof(cli);
  int fd = accept(s_listen, (struct sockaddr *)&cli, &cl);
  if (fd < 0)
    return;

  for (int i = 0; i < TCP_MAX_CONN; i++) {
    tcp_conn *c = &s_conns[i];
    if (c->state != CONN_FREE)
      continue;
    memset(c, 0, sizeof(*c));
    c->client_fd = fd;
    c->up_fd = -1;
    set_nonblock(c->client_fd);
    c->state = CONN_READING;
    c->start_ms = millis();
    c->doh_token = 0;
    return;
  }
  /* No free slot: reject. */
  close(fd);
}

static void try_flush_c2u(tcp_conn *c) {
  if (c->up_fd < 0 || c->c2u_off >= c->c2u_len)
    return;
  ssize_t n = send(c->up_fd, c->c2u + c->c2u_off, c->c2u_len - c->c2u_off, 0);
  if (n > 0) {
    c->c2u_off += (size_t)n;
  } else if (n < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
      return;
    conn_close(c);
  }
}

static void try_flush_u2c(tcp_conn *c) {
  if (c->client_fd < 0 || c->u2c_off >= c->u2c_len) {
    conn_close(c);
    return;
  }
  ssize_t n =
      send(c->client_fd, c->u2c + c->u2c_off, c->u2c_len - c->u2c_off, 0);
  if (n > 0) {
    c->u2c_off += (size_t)n;
  } else if (n < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
      return;
    conn_close(c);
    return;
  }
  if (c->u2c_off >= c->u2c_len)
    conn_close(c); /* one request per connection */
}

static void start_plain(tcp_conn *c) {
  c->doh_token = 0;
  c->up_fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (c->up_fd < 0) {
    conn_close(c);
    return;
  }
  set_nonblock(c->up_fd);
  c->c2u_off = 0;
  int r = connect(c->up_fd, (struct sockaddr *)&s_upstream, sizeof(s_upstream));
  if (r < 0 && errno != EINPROGRESS) {
    conn_close(c);
    return;
  }
  c->state = CONN_CONNECTING;
  c->start_ms = millis();
}

static uint32_t next_doh_token(void) {
  uint32_t tok;
  bool clash;
  do {
    tok = s_next_doh_token++;
    if (s_next_doh_token == 0) s_next_doh_token = 1;
    clash = false;
    for (int i = 0; i < TCP_MAX_CONN; i++) {
      if (s_conns[i].state == CONN_DOH_WAIT && s_conns[i].doh_token == tok) {
        clash = true;
        break;
      }
    }
  } while (clash);
  return tok;
}

/* DoH completion callback (main loop via doh_poll). */
static void tcp_doh_callback(uint32_t token, const uint8_t *resp, size_t len,
                             bool ok) {
  tcp_conn *c = NULL;
  for (int i = 0; i < TCP_MAX_CONN; i++) {
    if (s_conns[i].state == CONN_DOH_WAIT &&
        s_conns[i].doh_token == token) {
      c = &s_conns[i];
      break;
    }
  }
  if (!c) return;

  if (ok && resp && len > 0 && len <= TCP_MAX_MSG - 2) {
    c->u2c[0] = (uint8_t)((len >> 8) & 0xff);
    c->u2c[1] = (uint8_t)(len & 0xff);
    memcpy(c->u2c + 2, resp, len);
    c->u2c_len = 2 + len;
    c->u2c_off = 0;
    c->doh_token = 0;
    c->state = CONN_SENDING;
    c->start_ms = millis();
    return;
  }

  /* DoH failed: fall back to plain upstream with the saved query. */
  c->doh_token = 0;
  doh_note_fallback();
  start_plain(c);
}

static void tcp_relay_start_query(tcp_conn *c) {
  if (doh_pool_active()) {
    uint32_t tok = next_doh_token();
    c->doh_token = tok;
    size_t qlen = c->c2u_len - 2;
    doh_submit_rc rc = doh_submit(c->c2u + 2, qlen, TCP_MAX_MSG - 2,
                                  tcp_doh_callback, tok);
    if (rc != DOH_SUBMIT_REJECTED) {
      c->state = CONN_DOH_WAIT;
      c->start_ms = millis();
      return;
    }
    c->doh_token = 0;
    doh_note_fallback();
  }
  start_plain(c);
}

/* Read the full 2-byte length-prefixed query from the client. */
static void handle_reading(tcp_conn *c) {
  for (;;) {
    size_t want;
    if (c->c2u_len >= 2) {
      uint16_t msglen = (uint16_t)((c->c2u[0] << 8) | c->c2u[1]);
      if (msglen == 0 || msglen > TCP_MAX_MSG - 2) {
        conn_close(c);
        return;
      }
      want = (size_t)2 + msglen;
      if (c->c2u_len >= want) {
        c->c2u_len = want;
        tcp_relay_start_query(c);
        return;
      }
    } else {
      want = 2;
    }
    ssize_t n = recv(c->client_fd, c->c2u + c->c2u_len,
                     want - c->c2u_len, 0);
    if (n > 0) {
      c->c2u_len += (size_t)n;
      continue;
    }
    if (n == 0) {
      conn_close(c);
      return;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
      return;
    conn_close(c);
    return;
  }
}

static void handle_connecting(tcp_conn *c) {
  int err = 0;
  socklen_t el = sizeof(err);
  if (getsockopt(c->up_fd, SOL_SOCKET, SO_ERROR, &err, &el) < 0 || err != 0) {
    conn_close(c);
    return;
  }
  c->state = CONN_RELAY; /* now flush query + wait for upstream response */
  c->start_ms = millis();
  try_flush_c2u(c);
}

static void handle_relay_read_upstream(tcp_conn *c) {
  for (;;) {
    size_t want = 2;
    if (c->u2c_len >= 2) {
      uint16_t msglen = (uint16_t)((c->u2c[0] << 8) | c->u2c[1]);
      if (msglen == 0 || msglen > TCP_MAX_MSG - 2) {
        conn_close(c);
        return;
      }
      want = (size_t)2 + msglen;
      if (c->u2c_len >= want) {
        if (c->up_fd >= 0) {
          close(c->up_fd);
          c->up_fd = -1;
        }
        c->u2c_len = want;
        c->u2c_off = 0;
        c->state = CONN_SENDING;
        c->start_ms = millis();
        try_flush_u2c(c);
        return;
      }
    }
    ssize_t n = recv(c->up_fd, c->u2c + c->u2c_len, want - c->u2c_len, 0);
    if (n > 0) {
      c->u2c_len += (size_t)n;
      continue;
    }
    if (n == 0) {
      conn_close(c);
      return;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
      return;
    conn_close(c);
    return;
  }
}

void tcp_relay_poll(fd_set *rfds, fd_set *wfds) {
  if (s_listen >= 0 && FD_ISSET(s_listen, rfds))
    accept_client();

  for (int i = 0; i < TCP_MAX_CONN; i++) {
    tcp_conn *c = &s_conns[i];
    if (c->state == CONN_FREE)
      continue;

    uint32_t now = millis();
    uint32_t limit = (c->state == CONN_DOH_WAIT) ? TCP_DOH_WAIT_MS : TCP_IDLE_MS;
    if ((uint32_t)(now - c->start_ms) > limit) {
      if (c->state == CONN_DOH_WAIT) {
        /* Safety timeout: serve via plain fallback; late callback ignored. */
        c->doh_token = 0;
        doh_note_fallback();
        start_plain(c);
      } else {
        conn_close(c);
      }
      continue;
    }

    switch (c->state) {
    case CONN_READING:
      if (c->client_fd >= 0 && FD_ISSET(c->client_fd, rfds))
        handle_reading(c);
      break;
    case CONN_DOH_WAIT:
      break;
    case CONN_CONNECTING:
      if (c->up_fd >= 0 &&
          (FD_ISSET(c->up_fd, wfds) || FD_ISSET(c->up_fd, rfds)))
        handle_connecting(c);
      break;
    case CONN_RELAY:
      if (c->up_fd >= 0 && FD_ISSET(c->up_fd, wfds))
        try_flush_c2u(c);
      if (c->state == CONN_RELAY && c->up_fd >= 0 &&
          FD_ISSET(c->up_fd, rfds) && c->c2u_off >= c->c2u_len)
        handle_relay_read_upstream(c);
      break;
    case CONN_SENDING:
      if (c->client_fd >= 0 && FD_ISSET(c->client_fd, wfds))
        try_flush_u2c(c);
      break;
    default:
      break;
    }
  }
}

int tcp_relay_active(void) {
  int n = 0;
  for (int i = 0; i < TCP_MAX_CONN; i++)
    if (s_conns[i].state != CONN_FREE)
      n++;
  return n;
}
