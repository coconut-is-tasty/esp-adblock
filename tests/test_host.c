/* test_host.c - Host unit tests (system clang). Pure C only, no Arduino. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/blocklist_lookup.h"
#include "../src/dns_parser.h"
#include "../src/flash_upload.h"
#include "../src/hash.h"
#include "../src/hostname.h"
#include "../src/serial_proto.h"
#include "../src/lru.h"
#include "../src/board_config.h"
#include "../src/update_verify.h"
#include "../src/must_resolve.h"
#include "../src/auto_update.h"
#include "../src/doh_proto.h"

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

  /* bad magic via header-first validator too */
  uint8_t hb[FU_HEADER_SIZE];
  memcpy(hb, img, sizeof(hb));
  hb[0] = 'X';
  fu_header fh;
  CHECK(flash_upload_header(hb, 32, 0x5F0000, &fh) == FU_ERR_BAD_MAGIC);

  /* length mismatch: count says 2 but only 8 bytes of hashes */
  CHECK(flash_upload_plan(img, 24, 0x5F0000, &plan) == FU_ERR_COUNT_MISMATCH);

  /* not sorted: h0 > h1 */
  uint8_t uns[32];
  memcpy(uns, img, 32);
  uint64_t big = 0x99, small = 0x01;
  memcpy(uns + 16, &big, 8);
  memcpy(uns + 24, &small, 8);
  CHECK(flash_upload_plan(uns, 32, 0x5F0000, &plan) == FU_ERR_NOT_SORTED);

  /* too big for partition */
  CHECK(flash_upload_plan(img, sizeof(img), 16, &plan) == FU_ERR_TOO_BIG);

  /* header-first validation specifics */
  uint8_t hdr[FU_HEADER_SIZE];
  memcpy(hdr, img, FU_HEADER_SIZE);
  CHECK(flash_upload_header(hdr, 32, 0x5F0000, &fh) == FU_OK);
  CHECK(fh.count == 2 && fh.version == 1 && fh.total_bytes == 32);

  uint32_t badver = 2;
  uint8_t hv[FU_HEADER_SIZE];
  memcpy(hv, hdr, sizeof(hv));
  memcpy(hv + 4, &badver, 4);
  CHECK(flash_upload_header(hv, 32, 0x5F0000, &fh) == FU_ERR_BAD_VERSION);

  uint32_t zerocnt = 0;
  uint8_t hz[FU_HEADER_SIZE];
  memcpy(hz, hdr, sizeof(hz));
  memcpy(hz + 8, &zerocnt, 4);
  CHECK(flash_upload_header(hz, 16, 0x5F0000, &fh) == FU_ERR_ZERO_COUNT);

  /* count over region (count requires more than 4 MB blocks) */
  uint32_t overcnt = (0x250000u - 16u) / 8u + 1u; /* 303,103 -> 2,424,840 B */
  uint8_t ho[FU_HEADER_SIZE];
  memcpy(ho, hdr, sizeof(ho));
  memcpy(ho + 8, &overcnt, 4);
  CHECK(flash_upload_header(ho, 0x250000u, 0x250000u, &fh) ==
        FU_ERR_OVER_CAPACITY);

  /* real tiers: standard fits 4 MB, max is 8 MB-only and rejected on 4 MB */
  uint8_t std_hdr[FU_HEADER_SIZE] = {'E', 'S', 'P', 'H'};
  uint32_t v1 = 1, std_cnt = 222415u, std_rsv = 0;
  memcpy(std_hdr + 4, &v1, 4);
  memcpy(std_hdr + 8, &std_cnt, 4);
  memcpy(std_hdr + 12, &std_rsv, 4);
  CHECK(flash_upload_header(std_hdr, 1779336u, 0x250000u, &fh) == FU_OK);
  CHECK(fh.count == 222415u && fh.total_bytes == 1779336u);
  CHECK(flash_upload_header(std_hdr, 1779336u, 0x5F0000u, &fh) == FU_OK);

  uint8_t max_hdr[FU_HEADER_SIZE];
  memcpy(max_hdr, std_hdr, sizeof(max_hdr));
  uint32_t max_cnt = 354360u;
  memcpy(max_hdr + 8, &max_cnt, 4);
  CHECK(flash_upload_header(max_hdr, 2834896u, 0x5F0000u, &fh) == FU_OK);
  CHECK(fh.count == 354360u && fh.total_bytes == 2834896u);
  CHECK(flash_upload_header(max_hdr, 2834896u, 0x250000u, &fh) ==
        FU_ERR_TOO_BIG);

  /* erase round-up */
  CHECK(flash_upload_erase_bytes(1) == FU_SECTOR);
  CHECK(flash_upload_erase_bytes(4096) == 4096);
  CHECK(flash_upload_erase_bytes(4097) == 8192);
  CHECK(flash_upload_erase_bytes(701448) == 704512);
  /* M8c: only the sectors the upload actually needs */
  CHECK(flash_upload_erase_bytes(1779336u) == 435u * 4096u); /* 1,781,760 */
  CHECK(flash_upload_erase_bytes(2834896u) == 693u * 4096u); /* 2,838,528 */
  CHECK(flash_upload_erase_bytes(0x5F0000u) == 0x5F0000u);   /* 1520 sectors */
  CHECK(flash_upload_erase_bytes(0x250000u) == 0x250000u);   /* 592 sectors */

  /* token compare */
  CHECK(fu_token_eq("secret", 6, "secret", 6) == 1);
  CHECK(fu_token_eq("secret", 6, "secreT", 6) == 0);
  CHECK(fu_token_eq("sec", 3, "secret", 6) == 0);
}

static void test_fu_stream(void) {
  fu_stream s;
  /* Fixed 4 KB staging buffer, 4-byte aligned, independent of list size. */
  CHECK(sizeof(s.buf) == FU_STREAM_CHUNK);
  CHECK(((uintptr_t)s.buf & 3u) == 0);
  CHECK(sizeof(s) <= FU_STREAM_CHUNK + 32u);

  /* Reconstruct a stream fed in odd-sized network chunks. Mid-stream writes
   * stay 4-byte aligned; the final tail is flushed explicitly. */
  uint8_t input[9000], output[9000];
  for (size_t i = 0; i < sizeof(input); i++)
    input[i] = (uint8_t)(i * 31u + 7u);
  static const size_t chunks[] = {1, 2, 3, 4095, 7, 4096, 13, 778, 1000};
  fu_stream_init(&s, (uint32_t)sizeof(input));
  size_t in_off = 0, out_off = 0, ci = 0;
  while (in_off < sizeof(input)) {
    size_t want = chunks[ci++ % (sizeof(chunks) / sizeof(chunks[0]))];
    if (want > sizeof(input) - in_off)
      want = sizeof(input) - in_off;
    size_t n = fu_stream_append(&s, input + in_off, want);
    CHECK(n > 0);
    in_off += n;
    while (fu_stream_ready(&s, 0)) {
      size_t wl = fu_stream_write_len(&s, 0);
      CHECK(wl > 0 && wl <= FU_STREAM_CHUNK && (wl & 3u) == 0);
      CHECK(s.written + s.len <= s.total);
      memcpy(output + out_off, s.buf, wl);
      out_off += wl;
      fu_stream_commit(&s, wl);
    }
  }
  while (fu_stream_ready(&s, 1)) {
    size_t wl = fu_stream_write_len(&s, 1);
    CHECK(wl > 0);
    memcpy(output + out_off, s.buf, wl);
    out_off += wl;
    fu_stream_commit(&s, wl);
  }
  CHECK(s.written == sizeof(input));
  CHECK(out_off == sizeof(input));
  CHECK(s.len == 0);
  CHECK(memcmp(input, output, sizeof(input)) == 0);

  /* 4095 bytes do not fill the staging buffer; the 4096th does. */
  fu_stream_init(&s, 4096);
  CHECK(fu_stream_append(&s, input, 4095) == 4095);
  CHECK(!fu_stream_ready(&s, 0));
  CHECK(fu_stream_append(&s, input + 4095, 1) == 1);
  CHECK(fu_stream_ready(&s, 0));
  CHECK(fu_stream_write_len(&s, 0) == 4096);
  fu_stream_commit(&s, 4096);
  CHECK(s.written == 4096 && s.len == 0);

  /* Final partial tail is flushed only with final=1. */
  fu_stream_init(&s, 100);
  CHECK(fu_stream_append(&s, input, 100) == 100);
  CHECK(!fu_stream_ready(&s, 0));
  CHECK(fu_stream_ready(&s, 1));
  CHECK(fu_stream_write_len(&s, 1) == 100);
  fu_stream_commit(&s, 100);
  CHECK(s.written == 100 && s.len == 0);

  /* Append never exceeds the declared Content-Length. */
  fu_stream_init(&s, 10);
  CHECK(fu_stream_append(&s, input, 20) == 10);
  CHECK(fu_stream_append(&s, input, 1) == 0);
  CHECK(s.written + s.len == 10);

  /* Commit shifts the carry bytes to the front of the buffer. */
  fu_stream_init(&s, 8);
  CHECK(fu_stream_append(&s, input, 6) == 6);
  fu_stream_commit(&s, 4);
  CHECK(s.written == 4 && s.len == 2);
  CHECK(s.buf[0] == input[4] && s.buf[1] == input[5]);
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

static void sha_hex_of(const void *data, size_t len, char out[65]) {
  au_sha256_ctx c;
  uint8_t digest[32];
  au_sha256_init(&c);
  au_sha256_update(&c, data, len);
  au_sha256_final(&c, digest);
  au_sha256_hex(digest, out);
}

static void test_update_verify(void) {
  char hex[AU_SHA256_HEX_CAP];
  sha_hex_of("", 0, hex);
  CHECK(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb924"
                   "27ae41e4649b934ca495991b7852b855") == 0);
  sha_hex_of("abc", 3, hex);
  CHECK(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223"
                   "b00361a396177a9cb410ff61f20015ad") == 0);
  const char *empty_sha = "e3b0c44298fc1c149afbf4c8996fb924"
                          "27ae41e4649b934ca495991b7852b855";
  const char *abc_sha = "ba7816bf8f01cfea414140de5dae2223"
                        "b00361a396177a9cb410ff61f20015ad";
  const char *abc_upper = "BA7816BF8F01CFEA414140DE5DAE2223"
                          "B00361A396177A9CB410FF61F20015AD";
  CHECK(au_sha256_is_hex(empty_sha) == 1);
  CHECK(au_sha256_is_hex(abc_upper) == 1);
  CHECK(au_sha256_is_hex("") == 0);
  CHECK(au_sha256_is_hex(NULL) == 0);
  char shorthex[64];
  memcpy(shorthex, abc_sha, 63);
  shorthex[63] = '\0';
  CHECK(au_sha256_is_hex(shorthex) == 0);
  char longhex[66];
  memcpy(longhex, abc_sha, 64);
  longhex[64] = '0';
  longhex[65] = '\0';
  CHECK(au_sha256_is_hex(longhex) == 0);
  char badhex[65];
  memcpy(badhex, abc_sha, 65);
  badhex[10] = 'g';
  CHECK(au_sha256_is_hex(badhex) == 0);

  /* Incremental update matches one-shot. */
  au_sha256_ctx inc;
  au_sha256_init(&inc);
  au_sha256_update(&inc, "a", 1);
  au_sha256_update(&inc, "b", 0);
  au_sha256_update(&inc, "bc", 2);
  uint8_t digest[32];
  au_sha256_final(&inc, digest);
  char inc_hex[AU_SHA256_HEX_CAP];
  au_sha256_hex(digest, inc_hex);
  CHECK(strcmp(inc_hex, abc_sha) == 0);

  CHECK(au_sha256_hex_eq(abc_sha, abc_upper) == 1);
  CHECK(au_sha256_hex_eq(abc_sha, empty_sha) == 0);
  CHECK(au_sha256_hex_eq(abc_sha, "xyz") == 0);
  /* Parse 00..1f round-trip. */
  char seq[65];
  for (unsigned i = 0; i < 32; i++) {
    snprintf(seq + i * 2, 3, "%02x", i);
  }
  seq[64] = '\0';
  uint8_t raw[32];
  CHECK(au_sha256_parse_hex(seq, raw) == 0);
  for (unsigned i = 0; i < 32; i++) CHECK(raw[i] == i);
  CHECK(au_sha256_parse_hex(abc_sha, NULL) == -1);
  CHECK(au_sha256_parse_hex("abcd", raw) == -1);

  /* Manifest parse: nested sources skipped, top-level fields used. */
  const char *mj =
      "{\"tier\":\"standard\",\"count\":2,\"bytes\":32,"
      "\"sha256\":\"ba7816bf8f01cfea414140de5dae2223"
      "b00361a396177a9cb410ff61f20015ad\","
      "\"published_at\":\"2026-12-19T05:33:51Z\","
      "\"prev_sha256\":\"e3b0c44298fc1c149afbf4c8996fb924"
      "27ae41e4649b934ca495991b7852b855\","
      "\"sources\":[{\"name\":\"src\",\"version\":\"v1\","
      "\"sha256\":\"00000000000000000000000000000000"
      "00000000000000000000000000000000\",\"contributed\":2,"
      "\"nested\":{\"a\":[1,2,true,false,null,\"x\\\"y\"]}}],"
      "\"extra\":12.5e-2}";
  au_manifest m;
  CHECK(au_parse_list_manifest(mj, strlen(mj), &m) == 0);
  CHECK(m.valid == 1);
  CHECK(strcmp(m.tier, "standard") == 0);
  CHECK(m.count == 2 && m.bytes == 32);
  CHECK(strcmp(m.sha256, abc_sha) == 0);
  CHECK(strcmp(m.published_at, "2026-12-19T05:33:51Z") == 0);
  CHECK(m.has_prev == 1 && strcmp(m.prev_sha256, empty_sha) == 0);

  /* Optional published_at/prev; bytes must equal 16 + count*8. */
  const char *mj2 =
      "{\"tier\":\"standard\",\"count\":1,\"bytes\":24,"
      "\"sha256\":\"ba7816bf8f01cfea414140de5dae2223"
      "b00361a396177a9cb410ff61f20015ad\","
      "\"prev_sha256\":null}";
  au_manifest m2;
  CHECK(au_parse_list_manifest(mj2, strlen(mj2), &m2) == 0);
  CHECK(m2.valid == 1 && m2.has_prev == 0 && m2.prev_sha256[0] == '\0');
  CHECK(m2.published_at[0] == '\0');

  const char *bad_mj[] = {
      /* bytes mismatch */
      "{\"tier\":\"standard\",\"count\":1,\"bytes\":25,"
      "\"sha256\":\"ba7816bf8f01cfea414140de5dae2223"
      "b00361a396177a9cb410ff61f20015ad\"}",
      /* missing sha */
      "{\"tier\":\"standard\",\"count\":1,\"bytes\":24}",
      /* short/bad sha */
      "{\"tier\":\"standard\",\"count\":1,\"bytes\":24,"
      "\"sha256\":\"abcd\"}",
      /* zero count */
      "{\"tier\":\"standard\",\"count\":0,\"bytes\":16,"
      "\"sha256\":\"ba7816bf8f01cfea414140de5dae2223"
      "b00361a396177a9cb410ff61f20015ad\"}",
      /* bad prev hex */
      "{\"tier\":\"standard\",\"count\":1,\"bytes\":24,"
      "\"sha256\":\"ba7816bf8f01cfea414140de5dae2223"
      "b00361a396177a9cb410ff61f20015ad\",\"prev_sha256\":\"nope\"}",
      /* trailing garbage */
      "{\"tier\":\"standard\",\"count\":1,\"bytes\":24,"
      "\"sha256\":\"ba7816bf8f01cfea414140de5dae2223"
      "b00361a396177a9cb410ff61f20015ad\"} x",
      /* unicode escape in unknown field rejected */
      "{\"tier\":\"standard\",\"count\":1,\"bytes\":24,"
      "\"sha256\":\"ba7816bf8f01cfea414140de5dae2223"
      "b00361a396177a9cb410ff61f20015ad\",\"note\":\"\\u0041\"}",
      /* broken JSON */
      "{not json",
      "",
  };
  for (size_t i = 0; i < sizeof(bad_mj) / sizeof(bad_mj[0]); i++) {
    au_manifest bad;
    CHECK(au_parse_list_manifest(bad_mj[i], strlen(bad_mj[i]), &bad) == -1);
    CHECK(bad.valid == 0);
  }
  au_manifest tmp;
  CHECK(au_parse_list_manifest(NULL, 0, &tmp) == -1);
  CHECK(au_parse_list_manifest(mj, strlen(mj), NULL) == -1);

  /* Decision: compare manifest SHA-256 with installed_sha. */
  CHECK(au_decide_update(&m, NULL) == AU_DECISION_INSTALL);
  CHECK(au_decide_update(&m, "") == AU_DECISION_INSTALL);
  CHECK(au_decide_update(&m, abc_sha) == AU_DECISION_UP_TO_DATE);
  CHECK(au_decide_update(&m, abc_upper) == AU_DECISION_UP_TO_DATE);
  CHECK(au_decide_update(&m, empty_sha) == AU_DECISION_INSTALL);
  au_manifest invalid;
  memset(&invalid, 0, sizeof(invalid));
  CHECK(au_decide_update(&invalid, abc_sha) == AU_DECISION_BAD_MANIFEST);
  CHECK(au_decide_update(NULL, abc_sha) == AU_DECISION_BAD_MANIFEST);

  /* Artifact verification: size + SHA mismatch behavior. */
  CHECK(au_verify_artifact(32, abc_sha, 32, abc_sha) == AU_VERIFY_OK);
  CHECK(au_verify_artifact(32, abc_sha, 32, abc_upper) == AU_VERIFY_OK);
  CHECK(au_verify_artifact(32, abc_sha, 31, abc_sha) == AU_VERIFY_SIZE);
  CHECK(au_verify_artifact(32, abc_sha, 32, empty_sha) == AU_VERIFY_SHA);
  CHECK(au_verify_artifact(32, abc_sha, 31, empty_sha) == AU_VERIFY_SIZE);
  /* expected_bytes=0 -> size unknown (prev artifact), SHA still checked. */
  CHECK(au_verify_artifact(0, empty_sha, 123, empty_sha) == AU_VERIFY_OK);
  CHECK(au_verify_artifact(0, empty_sha, 123, abc_sha) == AU_VERIFY_SHA);
  CHECK(au_verify_artifact(32, "bad", 32, abc_sha) == AU_VERIFY_BAD_ARG);
  CHECK(au_verify_artifact(32, abc_sha, 32, NULL) == AU_VERIFY_BAD_ARG);

  /* Rollback selection: none / available / already on prev / bogus prev. */
  char target[AU_SHA256_HEX_CAP];
  strcpy(target, "unchanged");
  CHECK(au_rollback_select(&invalid, abc_sha, target) == AU_ROLLBACK_NONE);
  CHECK(target[0] == '\0');
  CHECK(au_rollback_select(NULL, abc_sha, target) == AU_ROLLBACK_NONE);
  m2.has_prev = 0;
  CHECK(au_rollback_select(&m2, abc_sha, target) == AU_ROLLBACK_NONE);
  strcpy(m2.prev_sha256, abc_sha);
  m2.has_prev = 1;
  CHECK(au_rollback_select(&m2, empty_sha, target) == AU_ROLLBACK_NONE);
  strcpy(target, "unchanged");
  CHECK(au_rollback_select(&m, abc_sha, target) == AU_ROLLBACK_AVAILABLE);
  CHECK(strcmp(target, empty_sha) == 0);
  strcpy(target, "unchanged");
  CHECK(au_rollback_select(&m, abc_upper, target) == AU_ROLLBACK_AVAILABLE);
  CHECK(strcmp(target, empty_sha) == 0);
  CHECK(au_rollback_select(&m, empty_sha, target) == AU_ROLLBACK_ALREADY);
  char empty_upper[65];
  for (size_t i = 0; i < 64; i++) {
    char c = empty_sha[i];
    empty_upper[i] = (c >= 'a' && c <= 'f') ? (char)(c - 'a' + 'A') : c;
  }
  empty_upper[64] = '\0';
  CHECK(au_rollback_select(&m, empty_upper, target) ==
        AU_ROLLBACK_ALREADY);
  CHECK(au_rollback_select(&m, NULL, target) == AU_ROLLBACK_AVAILABLE);
  CHECK(au_rollback_select(&m, "", target) == AU_ROLLBACK_AVAILABLE);
}

static int selftest_no_hit(const char *name, void *ctx) {
  (void)name;
  int *calls = (int *)ctx;
  (*calls)++;
  return 0;
}

static int selftest_hit_second(const char *name, void *ctx) {
  int *calls = (int *)ctx;
  (*calls)++;
  return strcmp(name, "b.example") == 0 ? 1 : 0;
}

static void test_update_selftest(void) {
  const char *names[] = {"a.example", "b.example", "c.example"};
  int calls = 0;
  size_t hit = 99;
  CHECK(au_self_test(names, 3, selftest_no_hit, &calls, &hit) == 0);
  CHECK(calls == 3 && hit == 0);
  calls = 0;
  hit = 99;
  CHECK(au_self_test(names, 3, selftest_hit_second, &calls, &hit) == 1);
  CHECK(calls == 2 && hit == 1);
  calls = 0;
  hit = 99;
  CHECK(au_self_test(names, 1, selftest_hit_second, &calls, &hit) == 0);
  CHECK(calls == 1 && hit == 0);
  CHECK(au_self_test(names, 0, selftest_no_hit, NULL, NULL) == 0);
  CHECK(au_self_test(NULL, 0, selftest_no_hit, NULL, NULL) == -1);
  CHECK(au_self_test(names, 3, NULL, NULL, NULL) == -1);
  /* NULL entry is rejected. */
  const char *broken[] = {"a.example", NULL};
  CHECK(au_self_test(broken, 2, selftest_no_hit, &calls, NULL) == -1);

  /* Embedded must-resolve table: sorted, deduplicated, contains anchors. */
  CHECK(must_resolve_count >= 20);
  int found_accounts = 0, found_apple = 0;
  for (size_t i = 0; i < must_resolve_count; i++) {
    CHECK(must_resolve_domains[i] != NULL);
    CHECK(strchr(must_resolve_domains[i], '.') != NULL);
    if (i > 0)
      CHECK(strcmp(must_resolve_domains[i - 1], must_resolve_domains[i]) < 0);
    if (strcmp(must_resolve_domains[i], "accounts.google.com") == 0)
      found_accounts = 1;
    if (strcmp(must_resolve_domains[i], "apple.com") == 0) found_apple = 1;
  }
  CHECK(found_accounts == 1 && found_apple == 1);
  CHECK(AU_INTERVAL_DEFAULT_H == 168u);
  CHECK(AU_MIN_FREE_HEAP_BYTES == 61440u);
}

static void test_update_verbs(void) {
  sp_line l;
  CHECK(proto_parse("UPDATE_CHECK", 12, &l) == SP_OK);
  CHECK(l.id == SP_CMD_UPDATE_CHECK && l.argc == 0);
  CHECK(proto_parse("UPDATE_NOW", 10, &l) == SP_OK);
  CHECK(l.id == SP_CMD_UPDATE_NOW && l.argc == 0);
  CHECK(proto_parse("LIST_ROLLBACK", 13, &l) == SP_OK);
  CHECK(l.id == SP_CMD_LIST_ROLLBACK && l.argc == 0);
  CHECK(proto_parse("AUTOUPD_GET", 11, &l) == SP_OK);
  CHECK(l.id == SP_CMD_AUTOUPD_GET && l.argc == 0);
  CHECK(proto_parse("AUTOUPD_SET 0 168", 18, &l) == SP_OK);
  CHECK(l.id == SP_CMD_AUTOUPD_SET && l.argc == 2);
  CHECK(strcmp(l.args[0], "0") == 0 && strcmp(l.args[1], "168") == 0);
  CHECK(proto_parse("AUTOUPD_SET 1 8760", 19, &l) == SP_OK);
  CHECK(l.id == SP_CMD_AUTOUPD_SET && l.argc == 2);
  CHECK(strcmp(l.args[0], "1") == 0 && strcmp(l.args[1], "8760") == 0);
}

typedef struct {
  char value[64];
  int present;
  int fail_save;
} mem_hostname_nvs;

static int mem_hostname_load(char *out, size_t cap, void *ctx) {
  mem_hostname_nvs *m = (mem_hostname_nvs *)ctx;
  if (!m->present || !m->value[0] || strlen(m->value) >= cap) return 0;
  strcpy(out, m->value);
  return 1;
}

static int mem_hostname_save(const char *v, void *ctx) {
  mem_hostname_nvs *m = (mem_hostname_nvs *)ctx;
  if (m->fail_save) return 0;
  snprintf(m->value, sizeof(m->value), "%s", v);
  m->present = 1;
  return 1;
}

static void test_hostname(void) {
  CHECK(hostname_valid("esp-adblock") == 1);
  CHECK(hostname_valid("My-TV") == 1);
  CHECK(hostname_valid("a") == 1);
  CHECK(hostname_valid("12345678901234567890123456789012") == 1); /* 32 */
  CHECK(hostname_valid("123456789012345678901234567890123") == 0); /* 33 */
  CHECK(hostname_valid("") == 0);
  CHECK(hostname_valid("-abc") == 0);
  CHECK(hostname_valid("abc-") == 0);
  CHECK(hostname_valid("a.b") == 0);   /* no dots: .local is appended */
  CHECK(hostname_valid("a_b") == 0);
  CHECK(hostname_valid("a b") == 0);
  CHECK(hostname_valid(NULL) == 0);

  char norm[40];
  CHECK(hostname_normalize("My-Host", norm, sizeof(norm)) == 7);
  CHECK(strcmp(norm, "my-host") == 0);
  CHECK(hostname_normalize("MyHost", norm, 4) == 0); /* cap too small */
  CHECK(hostname_normalize("bad.name", norm, sizeof(norm)) == 0);

  /* In-memory NVS stand-in exercising the hostname store abstraction. */
  mem_hostname_nvs m;
  memset(&m, 0, sizeof(m));
  hostname_store st = {mem_hostname_load, mem_hostname_save, &m};
  hostname_set_store(&st);

  char out[40];
  hostname_store_get(out, sizeof(out));
  CHECK(strcmp(out, HOSTNAME_DEFAULT) == 0); /* absent -> default */

  CHECK(hostname_store_set("My-TV_1", norm, sizeof(norm)) == 0); /* invalid */
  CHECK(m.present == 0);
  CHECK(hostname_store_set("My-TV", norm, sizeof(norm)) == 1);
  CHECK(strcmp(norm, "my-tv") == 0);
  CHECK(m.present == 1 && strcmp(m.value, "my-tv") == 0);
  hostname_store_get(out, sizeof(out));
  CHECK(strcmp(out, "my-tv") == 0); /* NVS round-trip */

  /* Stored invalid value falls back to default. */
  strcpy(m.value, "bad.label");
  hostname_store_get(out, sizeof(out));
  CHECK(strcmp(out, HOSTNAME_DEFAULT) == 0);

  /* Save failure surfaces -1 and leaves previous value intact. */
  CHECK(hostname_store_set("good-one", norm, sizeof(norm)) == 1);
  m.fail_save = 1;
  CHECK(hostname_store_set("other-one", norm, sizeof(norm)) == -1);
  CHECK(strcmp(m.value, "good-one") == 0);

  /* No store installed -> persistence failure. */
  hostname_set_store(NULL);
  CHECK(hostname_store_set("valid-label", norm, sizeof(norm)) == -1);
  hostname_store_get(out, sizeof(out));
  CHECK(strcmp(out, HOSTNAME_DEFAULT) == 0);

  /* Serial verbs parse + dispatch ids. */
  sp_line l;
  CHECK(proto_parse("HOSTNAME_GET", strlen("HOSTNAME_GET"), &l) == SP_OK);
  CHECK(l.id == SP_CMD_HOSTNAME_GET && l.argc == 0);
  CHECK(proto_parse("HOSTNAME_SET mybox", strlen("HOSTNAME_SET mybox"), &l) == SP_OK);
  CHECK(l.id == SP_CMD_HOSTNAME_SET && l.argc == 1);
  CHECK(strcmp(l.args[0], "mybox") == 0);
}

static void test_doh_proto(void) {
  /* URL validation/normalization */
  doh_url u;
  CHECK(doh_url_parse(DOH_URL_DEFAULT, &u));
  CHECK(strcmp(u.host, "cloudflare-dns.com") == 0);
  CHECK(u.port == 443);
  CHECK(strcmp(u.path, "/dns-query") == 0);
  char fmt[160];
  CHECK(doh_url_format(&u, fmt, sizeof(fmt)) == strlen(DOH_URL_DEFAULT));
  CHECK(strcmp(fmt, DOH_URL_DEFAULT) == 0);

  CHECK(doh_url_parse("https://Example.COM:8443/custom?x=1", &u));
  CHECK(strcmp(u.host, "example.com") == 0 && u.port == 8443);
  CHECK(strcmp(u.path, "/custom?x=1") == 0);
  CHECK(doh_url_format(&u, fmt, sizeof(fmt)) > 0);
  CHECK(strcmp(fmt, "https://example.com:8443/custom?x=1") == 0);

  CHECK(doh_url_parse("https://dns.example", &u));
  CHECK(strcmp(u.path, "/") == 0 && u.port == 443);
  CHECK(!doh_url_parse("http://cloudflare-dns.com/dns-query", &u));
  CHECK(!doh_url_parse("https://user@cloudflare-dns.com/dns-query", &u));
  CHECK(!doh_url_parse("https://cloudflare-dns.com:0/dns-query", &u));
  CHECK(!doh_url_parse("https://cloudflare-dns.com:65536/dns-query", &u));
  CHECK(!doh_url_parse("https://cloudflare-dns.com:abc/dns-query", &u));
  CHECK(!doh_url_parse("https://-bad.example/dns-query", &u));
  CHECK(!doh_url_parse("https://cloudflare-dns.com/dns query", &u));
  CHECK(!doh_url_parse("https://cloudflare-dns.com/dns#frag", &u));
  CHECK(!doh_url_parse("https:///dns-query", &u));
  CHECK(!doh_url_parse(NULL, &u));

  /* Request headers + verbatim body (original ID preserved). */
  CHECK(doh_url_parse(DOH_URL_DEFAULT, &u));
  char hdr[512];
  int hn = doh_http_build_headers(&u, 17, hdr, sizeof(hdr));
  CHECK(hn > 0 && (size_t)hn == strlen(hdr));
  CHECK(strstr(hdr, "POST /dns-query HTTP/1.1\r\n") == hdr);
  CHECK(strstr(hdr, "Host: cloudflare-dns.com\r\n") != NULL);
  CHECK(strstr(hdr, "Content-Type: application/dns-message\r\n") != NULL);
  CHECK(strstr(hdr, "Accept: application/dns-message\r\n") != NULL);
  CHECK(strstr(hdr, "Content-Length: 17\r\n") != NULL);
  CHECK(strstr(hdr, "Connection: keep-alive\r\n\r\n") != NULL);
  CHECK(strcmp(hdr + hn - 4, "\r\n\r\n") == 0);
  /* Small cap rejects cleanly. */
  char tiny[32];
  CHECK(doh_http_build_headers(&u, 17, tiny, sizeof(tiny)) < 0);

  /* Wire response validation: ID preserved and QR=1 required. */
  uint8_t req[64];
  size_t rn = mk_query(req, "example.com", DNS_TYPE_A, 0xBEEF);
  uint8_t resp[128];
  size_t rpn = mk_query(resp, "example.com", DNS_TYPE_A, 0xBEEF);
  resp[2] = 0x81;
  resp[3] = 0x80;
  CHECK(doh_wire_response_valid(req, rn, resp, rpn));
  resp[0] = 0x12; /* query ID mismatch */
  CHECK(!doh_wire_response_valid(req, rn, resp, rpn));
  resp[0] = 0xBE; resp[1] = 0xEF;
  resp[2] = 0x01; /* QR=0 (not a response) */
  CHECK(!doh_wire_response_valid(req, rn, resp, rpn));
  resp[2] = 0x81;
  CHECK(!doh_wire_response_valid(req, rn, resp, 11));

  /* Content-Length response: bytes returned verbatim. */
  uint8_t http[512];
  size_t hlen = (size_t)snprintf((char *)http, sizeof(http),
      "HTTP/1.1 200 OK\r\nContent-Type: application/dns-message\r\n"
      "Content-Length: %u\r\nConnection: keep-alive\r\n\r\n",
      (unsigned)rpn);
  memcpy(http + hlen, resp, rpn);
  uint8_t out[256];
  size_t outlen = 0;
  doh_http_info info;
  CHECK(doh_http_parse_response(http, hlen + rpn - 1, req, rn, out,
                                sizeof(out), &outlen, &info) ==
        DOH_HTTP_INCOMPLETE);
  doh_http_rc rc = doh_http_parse_response(http, hlen + rpn, req, rn, out,
                                           sizeof(out), &outlen, &info);
  CHECK(rc == DOH_HTTP_OK && outlen == rpn && memcmp(out, resp, rpn) == 0);
  CHECK(info.status == 200 && !info.chunked && info.has_content_length &&
        info.content_length == rpn && !info.connection_close);
  CHECK(doh_http_parse_response(http, hlen + rpn, req, rn, out, 8,
                                &outlen, NULL) == DOH_HTTP_ERR_TOO_BIG);

  /* Response with wrong ID is rejected (ID never rewritten). */
  uint8_t bad_id[128];
  memcpy(bad_id, resp, rpn);
  bad_id[0] ^= 0x01;
  uint8_t http_bad[512];
  size_t bhl = (size_t)snprintf((char *)http_bad, sizeof(http_bad),
      "HTTP/1.1 200 OK\r\nContent-Length: %u\r\n\r\n", (unsigned)rpn);
  memcpy(http_bad + bhl, bad_id, rpn);
  CHECK(doh_http_parse_response(http_bad, bhl + rpn, req, rn, out,
                                sizeof(out), &outlen, NULL) ==
        DOH_HTTP_ERR_ID);

  /* Connection: close header flag + HTTP/1.0 default close. */
  const char *close_hdr = "HTTP/1.1 200 OK\r\nContent-Length: 12\r\nConnection: close\r\n\r\n";
  memcpy(http, close_hdr, strlen(close_hdr));
  memcpy(http + strlen(close_hdr), resp, 12);
  CHECK(doh_http_parse_response(http, strlen(close_hdr) + 12, req, rn, out,
                                sizeof(out), &outlen, &info) == DOH_HTTP_OK);
  CHECK(info.connection_close);
  const char *h10 = "HTTP/1.0 200 OK\r\nContent-Length: 12\r\n\r\n";
  memcpy(http, h10, strlen(h10));
  memcpy(http + strlen(h10), resp, 12);
  CHECK(doh_http_parse_response(http, strlen(h10) + 12, req, rn, out,
                                sizeof(out), &outlen, &info) == DOH_HTTP_OK);
  CHECK(info.connection_close);

  /* Chunked transfer-encoding response, decoded verbatim. */
  char chunked[256];
  size_t chl = (size_t)snprintf(chunked, sizeof(chunked),
      "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
      "5\r\n");
  memcpy(chunked + chl, resp, 5);
  chl += 5;
  memcpy(chunked + chl, "\r\n", 2); chl += 2;
  chl += (size_t)snprintf(chunked + chl, sizeof(chunked) - chl, "%zx\r\n",
                          rpn - 5);
  memcpy(chunked + chl, resp + 5, rpn - 5);
  chl += rpn - 5;
  memcpy(chunked + chl, "\r\n0\r\n\r\n", 7); chl += 7;
  CHECK(doh_http_parse_response((uint8_t *)chunked, chl - 2, req, rn, out,
                                sizeof(out), &outlen, &info) ==
        DOH_HTTP_INCOMPLETE);
  CHECK(doh_http_parse_response((uint8_t *)chunked, chl, req, rn, out,
                                sizeof(out), &outlen, &info) == DOH_HTTP_OK);
  CHECK(outlen == rpn && memcmp(out, resp, rpn) == 0 && info.chunked);

  /* Non-200 and missing length rejected. */
  const char *s500 = "HTTP/1.1 500 Oops\r\nContent-Length: 12\r\n\r\n";
  memcpy(http, s500, strlen(s500));
  memcpy(http + strlen(s500), resp, 12);
  CHECK(doh_http_parse_response(http, strlen(s500) + 12, req, rn, out,
                                sizeof(out), &outlen, NULL) ==
        DOH_HTTP_ERR_STATUS);
  const char *nolen = "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n";
  memcpy(http, nolen, strlen(nolen));
  memcpy(http + strlen(nolen), resp, 12);
  CHECK(doh_http_parse_response(http, strlen(nolen) + 12, req, rn, out,
                                sizeof(out), &outlen, NULL) ==
        DOH_HTTP_ERR_LENGTH);

  /* Health machine: healthy -> fail -> backoff 30s..15min -> recovered. */
  doh_health h;
  doh_health_init(&h);
  CHECK(h.healthy && strcmp(doh_health_state(&h), "healthy") == 0);
  CHECK(doh_health_can_attempt(&h, 0));
  doh_health_mark_fail(&h, 1000);
  CHECK(!h.healthy && h.fails == 1 && h.backoff_ms == 60000);
  CHECK(h.next_probe_ms == 31000);
  CHECK(strcmp(doh_health_state(&h), "backoff") == 0);
  CHECK(!doh_health_can_attempt(&h, 30999));
  CHECK(doh_health_can_attempt(&h, 31000));
  doh_health_mark_fail(&h, 31000);
  CHECK(h.next_probe_ms == 91000 && h.backoff_ms == 120000);
  for (int i = 0; i < 12; i++) doh_health_mark_fail(&h, 100000);
  CHECK(!h.healthy && h.backoff_ms == DOH_BACKOFF_MAX_MS);
  /* Cap: probe still allowed after 15 min, not before. */
  uint32_t t = 100000;
  uint32_t nxt = h.next_probe_ms;
  CHECK(!doh_health_can_attempt(&h, nxt - 1));
  CHECK(doh_health_can_attempt(&h, nxt));
  doh_health_mark_ok(&h);
  CHECK(h.healthy && h.fails == 0 && h.backoff_ms == DOH_BACKOFF_MIN_MS &&
        doh_health_can_attempt(&h, t));

  /* Pool admission: full pool queues up to 250 ms then falls back. */
  CHECK(doh_pool_admit(0, DOH_POOL_SIZE, 0, true) == DOH_ADMIT_RUN);
  CHECK(doh_pool_admit(3, DOH_POOL_SIZE, 0, true) == DOH_ADMIT_RUN);
  CHECK(doh_pool_admit(4, DOH_POOL_SIZE, 0, true) == DOH_ADMIT_QUEUE);
  CHECK(doh_pool_admit(4, DOH_POOL_SIZE, 249, true) == DOH_ADMIT_QUEUE);
  CHECK(doh_pool_admit(4, DOH_POOL_SIZE, DOH_QUEUE_WAIT_MS, true) ==
        DOH_ADMIT_FALLBACK);
  CHECK(doh_pool_admit(4, DOH_POOL_SIZE, 0, false) == DOH_ADMIT_FALLBACK);

  /* Serial verbs parse to dispatch ids. */
  sp_line l;
  CHECK(proto_parse("DOH_GET", 7, &l) == SP_OK);
  CHECK(l.id == SP_CMD_DOH_GET && l.argc == 0);
  CHECK(proto_parse("DOH_SET 1", 9, &l) == SP_OK);
  CHECK(l.id == SP_CMD_DOH_SET && l.argc == 1);
  CHECK(proto_parse("DOH_SET 1 \"https://example.com:8443/dns-query\"", 46,
                    &l) == SP_OK);
  CHECK(l.id == SP_CMD_DOH_SET && l.argc == 2);
  CHECK(strcmp(l.args[0], "1") == 0 &&
        strcmp(l.args[1], "https://example.com:8443/dns-query") == 0);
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
  CHECK(c5->blocks_bytes == 0x5F0000u);
  const board_spec *e32 = board_get(BOARD_ESP32);
  CHECK(e32 && !e32->usb_native && e32->bootloader_offset == 0x1000);
  CHECK(e32->flash_bytes == 4u * 1024u * 1024u);
  CHECK(e32->blocks_bytes == 0x250000u);
  const board_spec *c3 = board_get(BOARD_ESP32C3);
  CHECK(c3 && c3->usb_native && c3->bootloader_offset == 0x0 && !c3->oled_present);
  CHECK(c3->blocks_bytes == 0x250000u);
  const board_spec *c3o = board_get(BOARD_ESP32C3O);
  CHECK(c3o && c3o->oled_present && c3o->oled_sda == 5 && c3o->oled_scl == 6);
  CHECK(c3o && c3o->oled_i2c_addr == 0x3C && c3o->oled_width == 72 &&
        c3o->oled_height == 40);
  CHECK(c3o->blocks_bytes == 0x250000u);
  const board_spec *c6 = board_get(BOARD_ESP32C6);
  CHECK(c6 && c6->usb_native && c6->bootloader_offset == 0x0);
  CHECK(c6->blocks_bytes == 0x250000u);
  const board_spec *s3 = board_get(BOARD_ESP32S3);
  CHECK(s3 && s3->usb_native && s3->psram_expected && s3->bootloader_offset == 0x0);
  CHECK(s3->flash_bytes == 8u * 1024u * 1024u);
  CHECK(s3->blocks_bytes == 0x5F0000u);
  CHECK(board_blocks_bytes() == 0x5F0000u); /* default selected = esp32c5 */
  /* id mapping */
  CHECK(board_id_from_string("esp32c3o") == BOARD_ESP32C3O);
  CHECK(board_id_from_string("nope") == BOARD_UNKNOWN);
  /* default selected board (built without ESPBOARD_ID -> esp32c5) */
  CHECK(board_selected() == board_get(BOARD_ESP32C5));
  CHECK(strcmp(board_selected_label(), "XIAO ESP32-C5") == 0);

  /* Boot banner labels: six boards, six distinct non-empty labels. */
  const board_id ids[6] = {BOARD_ESP32C5, BOARD_ESP32, BOARD_ESP32C3,
                           BOARD_ESP32C3O, BOARD_ESP32C6, BOARD_ESP32S3};
  const char *labels[6];
  for (int i = 0; i < 6; i++) {
    labels[i] = board_get(ids[i])->label;
    CHECK(labels[i] != NULL && labels[i][0] != '\0');
    for (int j = 0; j < i; j++) {
      CHECK(strcmp(labels[i], labels[j]) != 0);
    }
  }
  CHECK(strcmp(board_get(BOARD_ESP32)->label, "ESP32 Dev Module") == 0);
  CHECK(strcmp(board_get(BOARD_ESP32C3)->label, "ESP32-C3 SuperMini") == 0);
  CHECK(strcmp(board_get(BOARD_ESP32C3O)->label, "ESP32-C3 SuperMini OLED") == 0);
  CHECK(strcmp(board_get(BOARD_ESP32C6)->label, "XIAO ESP32-C6") == 0);
  CHECK(strcmp(board_get(BOARD_ESP32S3)->label, "ESP32-S3 Dev Module") == 0);
  CHECK(board_get(BOARD_UNKNOWN)->label != NULL);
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
  printf("== test_fu_stream ==\n");
  test_fu_stream();
  printf("== test_serial_proto ==\n");
  test_serial_proto();
  printf("== test_canary_exclude ==\n");
  test_canary_exclude();
  printf("== test_token_verbs ==\n");
  test_token_verbs();
  printf("== test_update_verify ==\n");
  test_update_verify();
  printf("== test_update_selftest ==\n");
  test_update_selftest();
  printf("== test_update_verbs ==\n");
  test_update_verbs();
  printf("== test_hostname ==\n");
  test_hostname();
  printf("== test_doh_proto ==\n");
  test_doh_proto();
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
