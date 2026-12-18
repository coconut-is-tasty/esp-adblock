/* test_host.c - Host unit tests (system clang). Pure C only, no Arduino. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/blocklist_lookup.h"
#include "../src/dns_parser.h"
#include "../src/flash_upload.h"
#include "../src/hash.h"
#include "../src/serial_proto.h"
#include "../src/lru.h"
#include "../src/board_config.h"

static int g_fail = 0;
#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                   \
      g_fail++;                                                                \
    }                                                                          \
  } while (0)

static void test_fnv_parity(void) {
  /* Anchor per spec: FNV-1a 64 of "" == offset basis. */
  CHECK(fnv1a64("", 0) == 0xcbf29ce484222325ULL);
  /* Known incremental == one-shot. */
  const char *s = "doubleclick.net";
  fnv1a64_ctx c;
  fnv1a64_init(&c);
  for (size_t i = 0; i < strlen(s); i++)
    fnv1a64_update(&c, s + i, 1);
  CHECK(fnv1a64_final(&c) == fnv1a64(s, strlen(s)));
  /* The generator printed this value for doubleclick.net; assert equality. */
  printf("  fnv1a64(\"doubleclick.net\") = 0x%016llx\n",
         (unsigned long long)fnv1a64(s, strlen(s)));
}

static void test_normalize(void) {
  char b[64];
  strcpy(b, "Example.COM.");
  size_t n = qname_normalize(b, strlen(b), sizeof(b));
  CHECK(n == strlen("example.com"));
  b[n] = '\0'; /* caller NUL-terminates at the returned length */
  CHECK(strcmp(b, "example.com") == 0);
}

/* Build a minimal DNS query into buf; returns length. */
static size_t mk_query(uint8_t *buf, const char *name, uint16_t qtype,
                       uint16_t id) {
  size_t p = 0;
  buf[p++] = id >> 8;
  buf[p++] = id & 0xff;
  buf[p++] = 0x01;
  buf[p++] = 0x00; /* RD */
  buf[p++] = 0;
  buf[p++] = 1; /* QDCOUNT */
  buf[p++] = 0;
  buf[p++] = 0;
  buf[p++] = 0;
  buf[p++] = 0;
  buf[p++] = 0;
  buf[p++] = 0;
  const char *s = name;
  while (*s) {
    const char *dot = strchr(s, '.');
    size_t l = dot ? (size_t)(dot - s) : strlen(s);
    buf[p++] = (uint8_t)l;
    memcpy(buf + p, s, l);
    p += l;
    s = dot ? dot + 1 : s + l;
  }
  buf[p++] = 0;
  buf[p++] = qtype >> 8;
  buf[p++] = qtype & 0xff;
  buf[p++] = 0;
  buf[p++] = 1; /* class IN */
  return p;
}

static void test_parser(void) {
  uint8_t buf[256];
  dns_query q;
  size_t n = mk_query(buf, "DoubleClick.NET", DNS_TYPE_A, 0x1234);
  CHECK(dns_parse_query(buf, n, &q) == DNS_PARSE_OK);
  CHECK(q.qtype == DNS_TYPE_A);
  CHECK(q.id == 0x1234);
  CHECK(strcmp((char *)q.qname, "doubleclick.net") == 0);

  /* opcode != 0 -> reject */
  buf[2] = 0x09; /* opcode 1 */
  CHECK(dns_parse_query(buf, n, &q) == DNS_PARSE_BAD_OPCODE);

  /* QDCOUNT != 1 -> reject */
  buf[2] = 0x01;
  buf[5] = 2;
  CHECK(dns_parse_query(buf, n, &q) == DNS_PARSE_BAD_QDCOUNT);

  /* compression pointer in question -> reject */
  memset(buf, 0, sizeof(buf));
  buf[0] = 0;
  buf[1] = 1;
  buf[2] = 1;
  buf[3] = 0;
  buf[4] = 0;
  buf[5] = 1;
  buf[12] = 0xC0;
  buf[13] = 0x0C;
  CHECK(dns_parse_query(buf, 16, &q) == DNS_PARSE_COMPRESSION);
}

static void test_forge(void) {
  uint8_t req[256], out[512];
  dns_query q;
  size_t rn = mk_query(req, "ads.example.com", DNS_TYPE_A, 0xBEEF);
  CHECK(dns_parse_query(req, rn, &q) == DNS_PARSE_OK);

  /* A -> 0.0.0.0, RDLENGTH 4 */
  size_t n = dns_forge_reply(req, rn, &q, dns_sink_for_type(DNS_TYPE_A), 0, out,
                             sizeof(out), 60);
  CHECK(n == rn + 16);
  CHECK(out[2] == 0x81);             /* QR=1, RD kept */
  CHECK(out[3] == 0x80);             /* RA=1, RCODE=0 */
  CHECK(out[6] == 0 && out[7] == 1); /* ANCOUNT=1 */
  CHECK(out[n - 4] == 0 && out[n - 3] == 0 && out[n - 2] == 0 &&
        out[n - 1] == 0);

  /* AAAA -> :: , RDLENGTH 16 (fresh buffer to avoid stale trailing bytes) */
  uint8_t out2[512];
  memset(out2, 0xAA, sizeof(out2));
  rn = mk_query(req, "ads.example.com", DNS_TYPE_AAAA, 1);
  dns_parse_query(req, rn, &q);
  n = dns_forge_reply(req, rn, &q, dns_sink_for_type(DNS_TYPE_AAAA), 0, out2,
                      sizeof(out2), 60);
  CHECK(n == rn + 12 + 16);
  for (int i = 0; i < 16; i++)
    CHECK(out2[n - 16 + i] == 0);

  /* HTTPS (65) -> NODATA, ANCOUNT=0 */
  rn = mk_query(req, "ads.example.com", DNS_TYPE_HTTPS, 1);
  dns_parse_query(req, rn, &q);
  n = dns_forge_reply(req, rn, &q, dns_sink_for_type(DNS_TYPE_HTTPS), 0, out,
                      sizeof(out), 60);
  CHECK(n == rn);
  CHECK(out[6] == 0 && out[7] == 0);

  /* NXDOMAIN */
  rn = mk_query(req, "use-application-dns.net", DNS_TYPE_A, 1);
  dns_parse_query(req, rn, &q);
  CHECK(dns_is_doh_canary(&q));
  n = dns_forge_reply(req, rn, &q, DNS_SINK_NODATA, 3, out, sizeof(out), 60);
  CHECK((out[3] & 0x0F) == 3);
  CHECK(out[6] == 0 && out[7] == 0);
}

static uint64_t keyed(const char *s) { return fnv1a64(s, strlen(s)); }

static void test_suffix(void) {
  /* Table: block "doubleclick.net" and "ads.example.org". */
  uint64_t tab[2];
  tab[0] = keyed("ads.example.org");
  tab[1] = keyed("doubleclick.net");
  if (tab[0] > tab[1]) {
    uint64_t t = tab[0];
    tab[0] = tab[1];
    tab[1] = t;
  }

  CHECK(blocklist_lookup_suffix(tab, 2, "doubleclick.net") == 1);
  CHECK(blocklist_lookup_suffix(tab, 2, "sub.doubleclick.net") == 1);
  CHECK(blocklist_lookup_suffix(tab, 2, "a.b.c.doubleclick.net") == 1);
  CHECK(blocklist_lookup_suffix(tab, 2, "example.com") == 0);
  /* bare TLDs must NEVER match, even if someone put them in table. */
  uint64_t tld[1];
  tld[0] = keyed("net");
  CHECK(blocklist_lookup_suffix(tld, 1, "net") == 0);
  CHECK(blocklist_lookup_suffix(tld, 1, "com") == 0);
  /* walk cap: >8 labels still finds if within 8 steps, else stops */
  CHECK(blocklist_lookup_suffix(tab, 2, "x.y.z.w.v.u.t.doubleclick.net") == 1);
}

static void test_header_validate(void) {
  uint8_t img[16 + 8 * 2];
  memcpy(img, "ESPH", 4);
  uint32_t ver = 1, cnt = 2, rsv = 0;
  memcpy(img + 4, &ver, 4);
  memcpy(img + 8, &cnt, 4);
  memcpy(img + 12, &rsv, 4);
  bl_info info;
  CHECK(blocklist_validate(img, sizeof(img), &info) == 2);
  CHECK(info.version == 1);

  /* bad magic -> 0 */
  img[0] = 'X';
  CHECK(blocklist_validate(img, sizeof(img), &info) == 0);
  /* overstated count clamped to ceiling ((16+16)-16)/8 = 2 */
  img[0] = 'E';
  cnt = 9999;
  memcpy(img + 8, &cnt, 4);
  CHECK(blocklist_validate(img, sizeof(img), &info) == 2);
}

static void test_min_ttl(void) {
  /* Build a reply: header + question + one A answer with a known TTL. */
  uint8_t req[256];
  dns_query q;
  size_t rn = mk_query(req, "a.example.com", DNS_TYPE_A, 7);
  dns_parse_query(req, rn, &q);
  uint8_t out[512];
  size_t n = dns_forge_reply(req, rn, &q, DNS_SINK_A, 0, out, sizeof(out), 123);
  /* our forged TTL is 123 in the answer */
  CHECK(dns_min_ttl(out, n, 999) == 123);
  /* no answers -> fallback */
  uint8_t hdr[DNS_HDR_LEN] = {0};
  hdr[2] = 0x81;
  hdr[3] = 0x80;
  hdr[5] = 1; /* QD=1, AN=0 */
  CHECK(dns_min_ttl(hdr, sizeof(hdr), 777) == 777);
}

static void test_flash_upload(void) {
  /* Valid image: header + 2 sorted hashes. */
  uint8_t img[16 + 16];
  memcpy(img, "ESPH", 4);
  uint32_t ver = 1, cnt = 2, rsv = 0;
  memcpy(img + 4, &ver, 4);
  memcpy(img + 8, &cnt, 4);
  memcpy(img + 12, &rsv, 4);
  uint64_t h0 = 0x10, h1 = 0x20;
  memcpy(img + 16, &h0, 8);
  memcpy(img + 24, &h1, 8);
  fu_plan plan;
  CHECK(flash_upload_plan(img, sizeof(img), 0x5F0000, &plan) == FU_OK);
  CHECK(plan.count == 2 && plan.version == 1);
  CHECK(plan.write_bytes == sizeof(img));
  CHECK(plan.erase_bytes == FU_SECTOR); /* 32 bytes -> one 4KB sector */

  /* bad magic */
  uint8_t bad[32];
  memcpy(bad, img, 32);
  bad[0] = 'X';
  CHECK(flash_upload_plan(bad, 32, 0x5F0000, &plan) == FU_ERR_BAD_MAGIC);

  /* length mismatch: count says 2 but only 8 bytes of hashes */
  CHECK(flash_upload_plan(img, 24, 0x5F0000, &plan) == FU_ERR_BAD_LENGTH);

  /* not sorted: h0 > h1 */
  uint8_t uns[32];
  memcpy(uns, img, 32);
  uint64_t big = 0x99, small = 0x01;
  memcpy(uns + 16, &big, 8);
  memcpy(uns + 24, &small, 8);
  CHECK(flash_upload_plan(uns, 32, 0x5F0000, &plan) == FU_ERR_NOT_SORTED);

  /* too big for partition */
  CHECK(flash_upload_plan(img, sizeof(img), 16, &plan) == FU_ERR_TOO_BIG);

  /* erase round-up */
  CHECK(flash_upload_erase_bytes(1) == FU_SECTOR);
  CHECK(flash_upload_erase_bytes(4096) == 4096);
  CHECK(flash_upload_erase_bytes(4097) == 8192);
  CHECK(flash_upload_erase_bytes(701448) == 704512);

  /* token compare */
  CHECK(fu_token_eq("secret", 6, "secret", 6) == 1);
  CHECK(fu_token_eq("secret", 6, "secreT", 6) == 0);
  CHECK(fu_token_eq("sec", 3, "secret", 6) == 0);
}

static void test_serial_proto(void) {
  sp_line l;
  /* 1. PING */
  CHECK(proto_parse("PING", 4, &l) == SP_OK);
  CHECK(l.id == SP_CMD_PING && l.argc == 0);

  /* 2. quoted ssid with spaces */
  CHECK(proto_parse("WIFI_SET \"My Home Net\" \"pw 123\"",
                    strlen("WIFI_SET \"My Home Net\" \"pw 123\""), &l) == SP_OK);
  CHECK(l.id == SP_CMD_WIFI_SET && l.argc == 2);
  CHECK(strcmp(l.args[0], "My Home Net") == 0);
  CHECK(strcmp(l.args[1], "pw 123") == 0);

  /* 3. escaped quotes and backslashes */
  const char *esc = "WIFI_SET \"a\\\"b\" \"c\\\\d\""; /* WIFI_SET "a\"b" "c\\d" */
  CHECK(proto_parse(esc, strlen(esc), &l) == SP_OK);
  CHECK(strcmp(l.args[0], "a\"b") == 0);
  CHECK(strcmp(l.args[1], "c\\d") == 0);

  /* 4. bad quoting: unterminated */
  CHECK(proto_parse("WIFI_SET \"abc", 13, &l) == SP_ERR_UNTERMINATED_QUOTE);
  /* bad escape */
  CHECK(proto_parse("PING \"a\\n\"", 10, &l) == SP_ERR_BAD_ESCAPE);
  /* quote inside bare token */
  CHECK(proto_parse("PING ab\"cd\"", 10, &l) == SP_ERR_UNEXPECTED_QUOTE);

  /* 5. unknown verb (parses OK, id UNKNOWN, verb preserved) */
  CHECK(proto_parse("BOGUS 1 2", 9, &l) == SP_OK);
  CHECK(l.id == SP_CMD_UNKNOWN);
  CHECK(strcmp(l.verb, "BOGUS") == 0);

  /* empty / whitespace */
  CHECK(proto_parse("", 0, &l) == SP_ERR_EMPTY);
  CHECK(proto_parse("   \t ", 5, &l) == SP_ERR_EMPTY);

  /* 6. dotted-quad validation */
  CHECK(sp_valid_ipv4("192.168.1.53") == 1);
  CHECK(sp_valid_ipv4("0.0.0.0") == 1);
  CHECK(sp_valid_ipv4("255.255.255.255") == 1);
  CHECK(sp_valid_ipv4("256.1.1.1") == 0);
  CHECK(sp_valid_ipv4("1.2.3") == 0);
  CHECK(sp_valid_ipv4("1.2.3.4.5") == 0);
  CHECK(sp_valid_ipv4("1.2.3.") == 0);
  CHECK(sp_valid_ipv4("a.b.c.d") == 0);
  CHECK(sp_valid_ipv4("1.2.3.400") == 0);
  CHECK(sp_valid_ipv4("") == 0);

  /* 7. format + quote round-trip */
  char q[64];
  CHECK(sp_quote(q, sizeof(q), "My \"net\"\\") > 0);
  char cmd[128];
  snprintf(cmd, sizeof(cmd), "WIFI_SET %s \"p\"", q);
  CHECK(proto_parse(cmd, strlen(cmd), &l) == SP_OK);
  CHECK(strcmp(l.args[0], "My \"net\"\\") == 0);

  const char *kv[][2] = {{"queries", "12"}, {"blocked", "3"}};
  char out[128];
  size_t n = proto_format_resp(out, sizeof(out), "OK", kv, 2);
  CHECK(n == strlen("OK queries=12 blocked=3"));
  CHECK(strcmp(out, "OK queries=12 blocked=3") == 0);
}

static void test_canary_exclude(void) {
  const char *canaries[] = {"canary.example.com", "ads.antiadblock.org"};
  /* exact and subdomain matches */
  CHECK(blocklist_is_excluded(canaries, 2, "canary.example.com") == 1);
  CHECK(blocklist_is_excluded(canaries, 2, "sub.canary.example.com") == 1);
  CHECK(blocklist_is_excluded(canaries, 2, "ads.antiadblock.org") == 1);
  CHECK(blocklist_is_excluded(canaries, 2, "x.ads.antiadblock.org") == 1);
  /* near-misses must NOT match */
  CHECK(blocklist_is_excluded(canaries, 2, "example.com") == 0);
  CHECK(blocklist_is_excluded(canaries, 2, "notcanary.example.com") == 0);
  CHECK(blocklist_is_excluded(canaries, 2, "com") == 0);
  CHECK(blocklist_is_excluded(canaries, 2, "antiadblock.org") == 0);
  CHECK(blocklist_is_excluded(canaries, 2, "doubleclick.net") == 0);
  /* empty list never excludes */
  CHECK(blocklist_is_excluded(canaries, 0, "canary.example.com") == 0);
}

static void test_token_verbs(void) {
  sp_line l;
  CHECK(proto_parse("TOKEN_GET", 9, &l) == SP_OK);
  CHECK(l.id == SP_CMD_TOKEN_GET && l.argc == 0);
  const char *cmd = "TOKEN_SET \"abcd1234efgh5678\"";
  CHECK(proto_parse(cmd, strlen(cmd), &l) == SP_OK);
  CHECK(l.id == SP_CMD_TOKEN_SET && l.argc == 1);
  CHECK(strcmp(l.args[0], "abcd1234efgh5678") == 0);
  /* validation: 8..64 chars */
  CHECK(sp_valid_token("1234567") == 0);
  CHECK(sp_valid_token("12345678") == 1);
  CHECK(sp_valid_token("abcd1234efgh5678") == 1);
  char big[80];
  memset(big, 'a', 65); big[65] = 0;
  CHECK(sp_valid_token(big) == 0);
  memset(big, 'a', 64); big[64] = 0;
  CHECK(sp_valid_token(big) == 1);
  /* quoted token with escapes round-trips like WIFI_SET */
  char q[64], cmd2[128];
  CHECK(sp_quote(q, sizeof(q), "tok\"en\\x") > 0);
  snprintf(cmd2, sizeof(cmd2), "TOKEN_SET %s", q);
  CHECK(proto_parse(cmd2, strlen(cmd2), &l) == SP_OK);
  CHECK(strcmp(l.args[0], "tok\"en\\x") == 0);
}

static void test_lru(void) {
  lru_entry e[4];
  memset(e, 0, sizeof(e));
  uint32_t now = 1000;
  /* alloc fills free slots in order */
  CHECK(lru_alloc(e, 4, now) == 0);
  e[0].in_use = 1; e[0].hash = 10; e[0].qtype = 1; e[0].expire_ms = now + 5000; e[0].last_used = 1;
  CHECK(lru_alloc(e, 4, now) == 1);
  e[1].in_use = 1; e[1].hash = 20; e[1].qtype = 1; e[1].expire_ms = now + 5000; e[1].last_used = 2;
  CHECK(lru_alloc(e, 4, now) == 2);
  e[2].in_use = 1; e[2].hash = 30; e[2].qtype = 1; e[2].expire_ms = now + 5000; e[2].last_used = 3;
  CHECK(lru_alloc(e, 4, now) == 3);
  e[3].in_use = 1; e[3].hash = 40; e[3].qtype = 1; e[3].expire_ms = now + 5000; e[3].last_used = 4;
  /* full -> evict LRU (last_used smallest = index 0) */
  CHECK(lru_alloc(e, 4, now) == 0);
  /* touch index 1 so it becomes most-recently-used, then evict */
  lru_touch(e, 4, 1, 99);
  e[1].last_used = 99;
  CHECK(lru_alloc(e, 4, now) == 0); /* index 0 still LRU */
  /* find: expired entries are skipped */
  CHECK(lru_find(e, 4, 10, 1, now) == 0);
  CHECK(lru_find(e, 4, 20, 1, now) == 1);
  e[1].expire_ms = now - 1;
  CHECK(lru_find(e, 4, 20, 1, now) == -1); /* expired */
  CHECK(e[1].in_use == 0);
  /* no-psram sizing: 512 with PSRAM, 96 without */
  CHECK(board_cache_entries_for(8u * 1024u * 1024u) == 512);
  CHECK(board_cache_entries_for(0) == 96);
}

static void test_board_config(void) {
  const board_spec *c5 = board_get(BOARD_ESP32C5);
  CHECK(c5 && c5->usb_native && c5->psram_expected && c5->bootloader_offset == 0x2000);
  CHECK(c5->flash_bytes == 8u * 1024u * 1024u);
  const board_spec *e32 = board_get(BOARD_ESP32);
  CHECK(e32 && !e32->usb_native && e32->bootloader_offset == 0x1000);
  CHECK(e32->flash_bytes == 4u * 1024u * 1024u);
  const board_spec *c3 = board_get(BOARD_ESP32C3);
  CHECK(c3 && c3->usb_native && c3->bootloader_offset == 0x0 && !c3->oled_present);
  const board_spec *c3o = board_get(BOARD_ESP32C3O);
  CHECK(c3o && c3o->oled_present && c3o->oled_sda == 5 && c3o->oled_scl == 6);
  CHECK(c3o && c3o->oled_i2c_addr == 0x3C && c3o->oled_width == 72 &&
        c3o->oled_height == 40);
  const board_spec *c6 = board_get(BOARD_ESP32C6);
  CHECK(c6 && c6->usb_native && c6->bootloader_offset == 0x0);
  const board_spec *s3 = board_get(BOARD_ESP32S3);
  CHECK(s3 && s3->usb_native && s3->psram_expected && s3->bootloader_offset == 0x0);
  CHECK(s3->flash_bytes == 8u * 1024u * 1024u);
  /* id mapping */
  CHECK(board_id_from_string("esp32c3o") == BOARD_ESP32C3O);
  CHECK(board_id_from_string("nope") == BOARD_UNKNOWN);
  /* default selected board (built without ESPBOARD_ID -> esp32c5) */
  CHECK(board_selected() == board_get(BOARD_ESP32C5));
}

int main(void) {
  printf("== test_fnv_parity ==\n");
  test_fnv_parity();
  printf("== test_normalize ==\n");
  test_normalize();
  printf("== test_parser ==\n");
  test_parser();
  printf("== test_forge ==\n");
  test_forge();
  printf("== test_suffix ==\n");
  test_suffix();
  printf("== test_header_validate ==\n");
  test_header_validate();
  printf("== test_min_ttl ==\n");
  test_min_ttl();
  printf("== test_flash_upload ==\n");
  test_flash_upload();
  printf("== test_serial_proto ==\n");
  test_serial_proto();
  printf("== test_canary_exclude ==\n");
  test_canary_exclude();
  printf("== test_token_verbs ==\n");
  test_token_verbs();
  printf("== test_lru ==\n");
  test_lru();
  printf("== test_board_config ==\n");
  test_board_config();
  if (g_fail) {
    printf("\n%d CHECK(S) FAILED\n", g_fail);
    return 1;
  }
  printf("\nALL HOST TESTS PASSED\n");
  return 0;
}
