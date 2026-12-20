# AGENTS.md — ESP-Adblock Project Bible

> Every future session MUST read this file first and keep it updated as milestones land.

WHAT: DNS-sinkhole ad-blocker on ESP32. Universal credential-free binary; in-browser flash +
USB-serial console + soft-AP provisioning; token-gated live blocklist upload over HTTP.
REPO/DEPLOY: root /Users/naminda/antigravity/esp-adblock; GitHub coconut-is-tasty/esp-adblock;
Pages = main /docs -> https://coconut-is-tasty.github.io/esp-adblock/. Agents COMMIT but NEVER
push/tag/release; print those commands for the human.
MILESTONES: M1/M2 DNS core (UDP+TCP :53, ESPH memory-mapped hash-set, PSRAM cache 512x544B on 8MB
boards / smaller SRAM LRU on no-PSRAM, watchdog + daily reboot). M3 :8080 /stats,/upload,/reset-wifi
with mutex-protected flash swap. M4 soft-AP "esp-adblock-setup" -> 192.168.4.1 + NVS creds + BOOT-hold.
M5 serial line protocol v1 (PING/STATS/WIFI_GET/WIFI_SET/WIFI_SET_STATIC/WIFI_CLEAR/REBOOT;
OK/ERR/EVENT; docs/SERIAL_PROTOCOL.md). M6 per-device upload token (NVS cfg/token, random 16-hex on
first boot, TOKEN_GET/TOKEN_SET, /upload rejects old baked default) + canary exclusion
(make_blocklist.py --exclude tools/canaries.txt; docs/CANARIES.md) + v1.0.0 release
(tag pushed; assets esp-adblock-firmware-v1.0.0.zip + blocklist-2026-12-16.bin; §12 historical). M7 multi-board
(src/board_config.*, tools/build_matrix.py, partitions/custom4.csv, src/oled.*; site board selector +
manifest-driven flasher + chip autodetect + connBoard + token row + section 12 release). M8a tiered
pipeline (lists/sources.standard.txt + sources.max.txt, tiers.json, pruning, allowlist, must-resolve,
manifest, license flags). M8b license remediation (Peter Lowe removed; lists/NOTICE.md +
LICENSE-GPL-3.0.txt; code MIT, compiled blocklist data GPL-3.0) + format-drift guards (>=95% declared
count, reject *. / +. wildcard drift, sample migrated URLs) + shared docs/firmware/lists/{standard,max}.
M8c streaming /upload: header-first 16-byte validation before any erase, per-board limit from
board_config/partition (8 MB 6,225,920 B, 4 MB 2,424,832 B; HTTP 413 naming limit; chunked 411),
4 KB staging stream (flat RAM, no full-body alloc), erase only ceil(len/4096)*4096 sectors in
WDT-safe chunks, lookup mutex held across swap (DNS pauses during upload), abort invalidates
partial table; site tier limits + /upload 413 row + swap-pause docs. M9a scheduled refresh CI:
.github/workflows/refresh-blocklists.yml validate weekly (cron 0 5 * * 1 + PR tools/lists; fresh
fetch both tiers + all guards, no commit, summary names failing source/guard) + publish monthly
(cron 0 5 1 * * + workflow_dispatch publish boolean; >15% count anomaly/must-resolve/capacity
gates abort publish + open issue "blocklist count anomaly: <tier>" with old/new + per-source
contributions; success rotates blocklist.bin -> blocklist.prev.bin, writes list-manifest.json,
updates lists/manifest.json, commits/pushes main with contents:write triggering Pages; GITHUB_TOKEN
needs repo Actions Read+write, optional BLOCKLIST_PUBLISH_TOKEN PAT secret if main protected;
make_blocklist.py adds --publish-dir + --prev-count hooks; tests for gate + rotation; README/AGENTS
release cadence + ~9.2 MB/publish repo-growth + future Pages-from-Actions note). M9b board HTTPS
auto-update: shared blocklist_install_stream() for /upload + pull, src/auto_update.[ch]/.cpp + pure-C
src/update_verify.[ch] + generated src/must_resolve.[ch]; NVS cfg/autoupd_enabled (default 1 PSRAM /
0 no-PSRAM), au_interval_h (168), autoupd_url, installed_sha, last_check_at, last_result; strict
HTTPS CA-bundle manifest+artifact fetch (no redirects/insecure), 60 KB heap guard, SHA-256 compare,
post-install must-resolve self-test + prev rollback; STATS adds last_check_at/last_result/installed_sha;
serial UPDATE_CHECK/UPDATE_NOW/LIST_ROLLBACK/AUTOUPD_GET/AUTOUPD_SET; docs/SERIAL_PROTOCOL.md; site
section 07 auto-update card (graceful without navigator.serial); host/pipeline tests.
M11 provisioning as a running state: non-blocking soft-AP :80 state machine
(provision_start/poll/active/stop) so serial, DNS/TCP :53, admin :8080, cache and watchdog
stay live on fresh boards (no reboot loop); WIFI_SET/portal POST saves NVS and switches to
STA without reboot; auto-update held during prov and armed on connect; per-board boot
banner from board_spec.label + [board] id/flash/psram line; prov-aware site console
(suppresses reset nudge/no-data state, silent reconnect, banner-truth #connBoard).
BLOCKLIST: standard 222,631 domains = 1,781,064 B (16-byte header + 222,631 x 8); max 354,473 =
2,835,800 B (8 MB boards only; 4 MB boards reject it). Manifest records distribution_license=GPL-3.0
and corresponding_source per tier. Shared bins: docs/firmware/lists/{standard,max}/blocklist.bin.
Upload limits: blocks region 8 MB = 0x5F0000 = 6,225,920 B (5.94 MiB); 4 MB = 0x250000 = 2,424,832 B
(2.31 MiB); `board_config` blocks_bytes + runtime s_part->size.
BOARD MATRIX (authoritative = partitions CSVs + docs/firmware/<id>/manifest.json):
 esp32c5 XIAO ESP32-C5 | 8M/8M PSRAM | native USB | boot 0x2000 | OTA | blocks 0x210000 (5.94MB) | SHIPPING+TESTED
 esp32   ESP32 Dev Module | 4M/no PSRAM | UART CP210x/CH340 | boot 0x1000 | single-app | blocks 0x1B0000 | AWAITING SIGN-OFF
 esp32c3 C3 SuperMini | 4M/no PSRAM | native USB | boot 0x0 | single-app | blocks 0x1B0000 | TESTED
 esp32c3o C3 SuperMini OLED | same as c3 + OLED (see corrected panel spec below) | AWAITING SIGN-OFF
 esp32c6 XIAO ESP32-C6 | 4M/no PSRAM | native USB | boot 0x0 | single-app | blocks 0x1B0000 | TESTED
 esp32s3 S3 Dev Module | 8M/8M PSRAM | native USB | boot 0x0 | OTA | blocks 0x210000 | AWAITING SIGN-OFF
 Awaiting hardware sign-off: esp32, esp32c3o, esp32s3; Hardware-tested: esp32c5
 (shipping), esp32c3, esp32c6. v1.1.0 gated on the remaining sign-offs.
WEBSITE: docs/index.html + styles.css + app.js, no build step. Flasher: esptool-js 0.7.1 pinned
(unpkg -> jsdelivr fallback), manifest-driven (firmware/<id>/manifest.json); fileArray data MUST be
new Uint8Array(buf) (a binary string throws "File 1 data must be a Uint8Array"); chip autodetect via
loader.chip.CHIP_NAME -> CHIP_FAMILY (keep esp32c3o when detected family is ESP32-C3). Flash click
handler MUST call navigator.serial.requestPort() as its first await (Web Serial user-activation
window ~5 s) and fail fast on cancel; firmware files download in parallel (Promise.all), never a
serial loop. Console: ONE
reader + ONE writer per session; teardownSerial() awaited before every open / on disconnect / on
device-loss; run-mode setSignals; app-ready gating on the "=== esp-adblock" banner + ~1200ms fallback
+ reset-nudge + never a false "Connected"; content-routed OK (queries= / ssid= / token=); 2s live
STATS poll; token row TOKEN_GET/TOKEN_SET.
PITFALLS: design-AI paste corruption ("& &", "= >", "textCont ent", "co nst", "catch ()", "port Open",
trailing spaces inside BOARDS/CHIP_FAMILY/selectors/classList, cmd+"\n " framing, mangled
escapeQuoted/parseKvPairs/escapeHtml/checkBannerLine regexes) -> always node --check + grep gates
before installing site files. IP collision (curl -v shows same source IP). Client isolation /
different subnets. Charge-only USB cables. Classic ESP32 needs CP210x/CH340 driver + DTR/RTS.
Native-USB boards need USB-CDC-on-boot for the console. No-PSRAM -> SRAM LRU fallback.
BUILD/TEST: make test (host tests). tools/build_matrix.py emits per-board bins + manifests; DISCOVER
FQBN option keys via `arduino-cli board list-options <fqbn>` (never hardcode from memory; fail loud on
invalid keys). C5 regression guard: custom8 offsets + 512-entry cache + 222,631 standard count + serial grammar
unchanged; app.bin < 2MB.
CONVENTIONS: commit msgs "Mx: ..." / "fix(web): ..."; secrets.h gitignored, never staged; .gitignore
allows docs/*.css/js + docs/firmware/<id>/*.bin + manifest.json; never edit the site to hide a
manifest mismatch (fix the build matrix); never push/tag/release.
HARDWARE: XIAO ESP32-C5, ESP32-C3 SuperMini and XIAO ESP32-C6 hardware-tested. ESP32-C3
SuperMini OLED owned/incoming (corrected spec below). ESP32 Dev Module and ESP32-S3
Dev Module awaiting hardware sign-off.

## Corrected C3-OLED panel spec (M7c)

- Actual panel: 0.42 inch, **72×40** pixels, SSD1306, I2C address **0x3C**, SDA=**GPIO5**, SCL=**GPIO6**.
- The earlier oversized-panel assumption was WRONG; use 72×40 everywhere (firmware, board_config, site, README).
- Driver: 5 pages (40/8), 72 columns; SSD1306 GDDRAM window column offset 28 = (128-72)/2;
  multiplex ratio 0x27 (40-1). Init sequence follows u8g2 `SSD1306_72X40_ER`
  (`csrc/u8x8_d_ssd1306_72x40.c`, `u8x8_d_ssd1306_72x40_er_init_seq`, EastRising 0.42" panel):
  clock 0x80, mux 0x27, offset 0x00, IREF 0x30, charge pump 0x14, horizontal addressing,
  segment remap 0xA1, COM scan dec 0xC8, COM pins 0x12, contrast 0xAF, precharge 0x22, VCOMH 0x20,
  deactivate scroll 0x2E, display on 0xAF.
- Font/layout: 5×7 tight (5 px/char, no inter-character gap) so a 13-char IPv4 such as
  10.163.133.99 = 65 px fits in 72 px; <=5 lines; render brand / IP / blocked / queries.
- OLED task reads stats snapshots via `dns_server_stats()` and never takes the lookup mutex;
  OLED code is compiled out on non-OLED boards (`#if defined(ESPBOARD_OLED)`).

## M8c upload + verified state (2026-12-18)

- `/upload` streams header-first: only the 16-byte ESPH header is read before validation
  (`flash_upload_header`); bad magic/version/count/length returns 400 and never touches flash.
  Content-Length 0 or > blocks limit returns 413 with comma-formatted limit; Transfer-Encoding:
  chunked returns 411. Per-board limit is derived from actual `blocks` partition (fallback
  `board_config.blocks_bytes`), not hardcoded in the handler.
- Peak upload RAM is ~9 KB static (4 KB `fu_stream` staging + 4 KB HTTP `s_rx` + existing request
  buffer), independent of list size; no full-body allocation (old `HTTP_MAX_BODY` removed).
  No-PSRAM board evidence: connected C5 running older test firmware reported `heap_free=101652`,
  `psram_free=0`; site `/stats` sample on PSRAM C5 shows `heap_free=182440`, `psram_free=7961504`.
- Swap holds the lookup mutex from `blocklist_store_upload_begin` through `finish`/`abort`:
  DNS answers pause during erase/write (site warns ~10–30 s; bench timing pending). Erase is only
  `ceil(content_len/4096)*4096` bytes (standard 435 sectors, max 693) in 64 KB WDT-safe chunks;
  writes flush 4 KB aligned chunks via `esp_partition_write` with WDT reset + yield. Abort/short
  read/validation failure invalidates the header sector and falls back rather than serving a partial.
- `make test` passes (includes `test_flash_upload`, `test_fu_stream` alignment/tail/erase math,
  4 MB max rejection, bad magic/version/count mismatch/over-capacity, board `blocks_bytes`).
  `python3 tools/build_matrix.py` rebuilt all six bins/manifests; flash offsets, partition CSVs,
  PSRAM/SRAM cache sizing, DNS lookup path, serial grammar, and token auth unchanged.
- Rebuilt after PSRAM build-define fix: `app_bytes`: esp32c5 1,066,607; esp32 938,928;
  esp32c3 1,013,927; esp32c3o 1,040,925; esp32c6 1,000,646; esp32s3 922,731. Site `BOARDS`
  app labels updated; section 12 + `release/` untouched.
- Hardware bench pending on the desk C5: flash new `app.bin`, confirm `STATS blocklist=222631`,
  standard/max upload with per-device token, measure DNS pause duration, bad-header 400 (old list
  still serving), old baked token 401, and later 4 MB-board max → 413 naming 2,424,832 B.
  Never commit or print the board's NVS token.

### M8c PSRAM + TWDT fix (verified desk C5)

- Root cause of `[psram] NOT FOUND`: `build_matrix.py` passed `--build-property
  build.defines=-DESPBOARD_ID=<id>`, overriding the board menu's `build.defines=-DBOARD_HAS_PSRAM`
  for `PSRAM=enabled` C5/S3 builds. Now injects `-DESPBOARD_ID`/`-DESPBOARD_OLED` via
  `compiler.{c,cpp}.extra_flags`, leaves board menu defines intact, requires the PSRAM menu option
  when specified (no silent skip), and asserts `-DBOARD_HAS_PSRAM` presence/absence per board from
  `compile_commands.json`.
- TWDT: C5/S3 libs default `CONFIG_ESP_TASK_WDT_INIT=y`, so calling `esp_task_wdt_init()` in
  `setup()` logged already-initialized. Now uses `esp_task_wdt_reconfigure()` when TWDT is already
  running, else `init`, and subscribes loop once.
- Desk C5 reflashed with rebuilt `app.bin`: `[psram] boot: heap_caps total=8388608 B (8.0 MB)`,
  `[cache] 512 entries x 544 B = 278528 B in PSRAM`, heap 147,904 B, `psram_free=8103216`,
  `blocklist=<current tier count at the time>`, no TWDT error.

## M9a release cadence + CI (2026-12-19)

- Workflow `.github/workflows/refresh-blocklists.yml` has two jobs:
  - **validate**: weekly `cron '0 5 * * 1'` and pull requests touching `tools/**` or
    `lists/**`. Fresh fetch (`--refresh`, no cache), builds both tiers, runs capacity,
    must-resolve, declared-count >=95%, and wildcard-drift guards. Never commits; on failure the
    workflow fails and writes a job summary naming the failing source/guard.
  - **publish**: monthly `cron '0 5 1 * *'` and `workflow_dispatch` with boolean `publish`
    (`false` = validate only). Fresh fetch/stage-build both tiers; safety gates check >15%
    count deviation against the currently published tier count (opens/updates GitHub issue
    titled `blocklist count anomaly: <tier>` with old/new counts + per-source contributions and
    aborts), and abort + issue on guard/capacity failures. On success rotates
    `docs/firmware/lists/<tier>/blocklist.bin` -> `blocklist.prev.bin`, writes the new
    `blocklist.bin` + `list-manifest.json` (`tier,count,bytes,sha256,published_at,prev_sha256,
    sources[{name,version,sha256,contributed}]`), refreshes `lists/manifest.json`, commits and
    pushes to `main`; the push triggers the existing Pages redeploy.
- Secret/permission setup: job uses `contents: write` + `issues: write` with the automatic
  `GITHUB_TOKEN`; repo must enable Settings -> Actions -> General -> Workflow permissions ->
  Read and write permissions. Optional fine-grained PAT repository secret
  `BLOCKLIST_PUBLISH_TOKEN` (Contents + Issues read/write) is preferred when present (needed if
  `main` is protected).
- `tools/make_blocklist.py` adds only `--publish-dir DIR` (rotation + list-manifest) and
  `--prev-count FILE` (JSON `{"standard":N,"max":N}` hook; >15% deviation aborts before writing
  outputs). Pure helpers + tests in `tests/test_blocklist_pipeline.py` cover the anomaly gate
  (exactly 15% allowed, >15% blocked) and prev rotation/list-manifest schema.
- Repo growth: ~9.2 MB per publish including rotated prev copies (standard 1.78 MB x2 + max
  2.84 MB x2); future option is Pages-from-Actions artifact deployment instead of committing
  every monthly binary.
- Lead commit: `M9a: scheduled blocklist refresh CI (validate weekly, publish monthly) with
  anomaly gate + prev rotation + list manifests`.

## M9b board auto-update (2026-12-19)

- Pure-C `src/update_verify.[ch]`: SHA-256 + hex helpers, top-level manifest parser (requires
  tier/count/bytes/sha256, `bytes == 16 + count*8`, 64-hex SHA, skips nested `sources`, rejects
  `\uXXXX`), update decision (`INSTALL`/`UP_TO_DATE`/`BAD_MANIFEST` by comparing manifest SHA to
  `installed_sha`), artifact size/SHA verify, must-resolve callback self-test, rollback selection
  (`NONE`/`AVAILABLE`/`ALREADY`, rejects prev == manifest SHA).
- `src/must_resolve.[ch]` generated from `lists/must_resolve.txt` (33 sorted names) via
  `tools/gen_embedded.py`; the generator also produces `src/embedded_list.c` as before.
- Shared `blocklist_install_stream(read_cb, total)` in `src/blocklist_store.cpp` used by both
  `/upload` and the pull path: header-first 16-byte validation before any erase, needed-only erase
  (`ceil(len/4096)*4096` in 64 KB WDT-safe chunks), 4 KB staging stream, abort invalidates the
  partial table, post-write count check. `/upload` status messages/401/411/413/400 preserved.
- NVS namespace `cfg` keys (<=15 chars): `autoupd_enabled` (default 1 when PSRAM present else 0),
  `au_interval_h` (default 168, range 1..8760), `autoupd_url` (must be `https://`; default
  `https://coconut-is-tasty.github.io/esp-adblock/firmware/lists`), `installed_sha`,
  `last_check_at`, `last_result`.
- `src/auto_update.cpp`: low-priority task with boot delay 30 s, hourly retry on failure, interval
  scheduling via uint64 `esp_timer_get_time()`, SNTP time validity check; strict HTTPS fetch via
  `NetworkClientSecure` + `HTTPClient` with `useBuiltinCACertBundle()`, redirects disabled, never
  `setInsecure()`; manifest tier `standard`; abort download when free heap < 60 KB; install
  candidate; on SHA mismatch invalidate; after install run embedded must-resolve lookups, any hit
  invalidates + logs `self-test failed`, then downloads manifest `prev_sha256` `blocklist.prev.bin`
  and installs it (`rolled_back`) or stays invalidated (`selftest_failed`/`rollback_failed`).
  Result tokens: `up_to_date`, `available`, `updated`, `rolled_back`, `rollback_ok`,
  `already_prev`, `check_failed`, `bad_manifest`, `download_failed`, `verify_failed`,
  `selftest_failed`, `rollback_failed`, `heap_low`, `no_wifi`. Emits
  `EVENT update_result result=<token> installed_sha=<64hex|none> last_check_at=<epoch>`.
- `/stats` JSON and serial `STATS` add `last_check_at`, `last_result`, `installed_sha`
  (`none` if unset); `/upload` updates `installed_sha` after successful install; boot syncs
  `installed_sha` from the mapped ESPH partition.
- Serial verbs: `UPDATE_CHECK`, `UPDATE_NOW`, `LIST_ROLLBACK` (async `OK started` or `ERR busy`,
  result via `EVENT update_result`), `AUTOUPD_GET` (`OK enabled=<0|1> interval_h=<n> busy=<0|1>`),
  `AUTOUPD_SET <enabled> <interval_h>` (`OK saved`; errors `bad_enabled`, `bad_interval`,
  `interval_range`, `nvs_write`). `autoupd_enabled` gates only the periodic task; manual verbs
  still run when 0. Documented in `docs/SERIAL_PROTOCOL.md`.
- Site section 07 auto-update card: installed/available count + short SHA, last check/result,
  Check now / Update now / Rollback buttons over serial; fetches
  `firmware/lists/standard/list-manifest.json` for available info; static default-on/off +
  DNS-pause/rollback notes; graceful when `navigator.serial` is absent (buttons disabled, hint
  shown). `EVENT update_result` updates the card + toast and refreshes `STATS`.
- Host tests added (SHA-256 vectors, manifest parse/compare incl. nested sources/`\u` rejection,
  bytes/SHA mismatch, self-test pass/hit callback, rollback selection, serial verbs, embedded
  must-resolve table); Python tests cover `gen_embedded` output parity.
- `make test` passes. `node --check docs/app.js` + paste-safety gates pass; headless site check
  (live manifest fixture + mocked Web Serial) shows zero console errors and correct
  Check/Update/Rollback/event states.
- Pending desk-C5 hardware bench (see below / next prompt checklist); never commit/print the
  board's NVS token.
- Lead commit: `M9b: board auto-update over HTTPS with post-install must-resolve self-test and
  prev-artifact rollback; serial verbs + site card`.

## M11 provisioning state + per-board banner (2026-12-19)

- Boot banner is per-board: `board_spec.label` ("XIAO ESP32-C5", "ESP32 Dev Module",
  "ESP32-C3 SuperMini", "ESP32-C3 SuperMini OLED", "XIAO ESP32-C6", "ESP32-S3 Dev Module")
  printed as `=== esp-adblock M6 (<label>) ===`; `[board] id=<id> flash=<B> psram=<B>`
  reports the runtime sizes; `[ready] ... board=<id>` is unchanged. Host test asserts six
  distinct labels.
- Provisioning is a first-class running state: `provision_start()` / `provision_poll()` /
  `provision_active()` / `provision_stop()` in `src/provision.cpp` implement a non-blocking
  accept/read/send state machine (no while/delay I/O loops). Fresh boards now bring up
  DNS :53, TCP :53, admin :8080, cache, watchdog, the auto-update task and the serial
  parser; `[prov] waiting for credentials (serial WIFI_SET or web portal both live)`
  precedes `[ready]`.
- `WIFI_SET` / `WIFI_SET_STATIC` (or the portal POST) saves NVS and requests reconnect:
  the loop stops the setup AP, switches to STA and clears the prov state. The station
  transition emits `EVENT wifi_connected` and calls `auto_update_arm()`; the boot check is
  held during provisioning (`auto_update_init(false)`).
- Site console is prov-aware: `provMode` is set by `[prov]` / `prov_started` /
  `setup server` lines and cleared by `wifi_connected` / `[ready]`; while set it suppresses
  the reset nudge and the "no data" degraded state and logs one provisioning hint.
  Disconnect/read errors during an in-flight reset/reconnect are dim logs with a silent
  reconnect (no error-toast spam). `#connBoard` uses the banner parenthetical as truth,
  falls back to the selected board label when absent, and updates when chip autodetect
  switches `activeId` mid-flash.

## Verified baseline (Step 0, 2026-12-18)

- Working tree clean on `main`, level with `origin/main` (0 ahead / 0 behind, `git status -sb` = `## main...origin/main`).
- Tag `v1.0.0` exists locally and on `origin`, pointing at `ec59a3d` (M6: per-device upload token, canary --exclude, v1.0.0 release prep).
- Current HEAD before M7c: `17083ba fix(web): align site BOARDS/static text to per-board manifests ...; finish M7 site integration`.
- `main` has not been pushed ahead of origin; M7/M7b/M7c commits are local until the human pushes.

## M10a mDNS / DNS-SD discovery (2026-12-20)

- ESPmDNS only (no new deps): `src/mdns_adv.[ch]/.cpp` starts the responder on
  station connect and from `provision_start()` so `<hostname>.local` resolves on the
  LAN and on the `esp-adblock-setup` soft-AP before any credentials exist. Host
  advertises A + AAAA (IPv6 enabled; IDF mDNS predefined STA + AP netifs).
- DNS-SD: `_http._tcp` port `8080`, instance `ESP-Adblock admin`, TXT `board=<id>`
  and `ver=M6`. Log line: `[mdns] host=<label>.local url=http://<label>.local:8080
  service=_http._tcp instance="ESP-Adblock admin" board=<id> ver=M6 records=A+AAAA`.
- Pure-C `src/hostname.[ch]`: validates 1..32 chars `[A-Za-z0-9-]`, no dots, no
  leading/trailing `-`; lowercases; NVS `cfg/hostname` via pluggable store callbacks
  (device backend in `mdns_adv.cpp`, in-memory store in host tests). Default
  `esp-adblock` -> `http://esp-adblock.local:8080`; invalid stored values fall back.
- Serial verbs: `HOSTNAME_GET` -> `OK hostname=<label>`; `HOSTNAME_SET <label>` ->
  `OK saved hostname=<label>` (lowercased), errors `ERR bad_hostname` /
  `ERR nvs_write`; restarts mDNS live. Documented in `docs/SERIAL_PROTOCOL.md`.
- Site: §06 cyan callout + §07 lead/curl show `http://esp-adblock.local:8080` beside
  the IP; troubleshooting row for `.local` not resolving (multicast/VLAN/isolation,
  setup-AP name, custom label).
- Tests/build: `test_hostname` (validation, normalization, NVS round-trip via
  in-memory store, save failure, verb parse), `make test` green, all six boards
  compiled (`build_matrix.py`): C5 1,353,021 B, S3 1,185,119 B, 4 MB boards
  1,204,640–1,325,131 B (< 1,703,936 B slot). `node --check docs/app.js` OK and
  headless docs check 0 console errors / 0 failed requests.
- Commit: `M10a: mDNS/DNS-SD discovery + configurable hostname (LAN + setup AP)`.
  Hardware bench pending: resolve `esp-adblock.local` on LAN + setup AP, check
  A/AAAA + `_http._tcp` browse (txt board/ver), HOSTNAME_SET round-trip + mDNS
  re-init.

## M10b DoH upstream with TLS pool (2026-12-20)

- Clean queries on 8 MB PSRAM boards (C5/S3) now leave through a persistent
  pool of **4 strict-TLS HTTPS connections** (`src/doh.cpp` + `src/doh.h`,
  pure-C helpers in `src/doh_proto.[ch]`), one in-flight query per connection,
  no pipelining, TLS session resumption. The client's **original DNS wire
  bytes** are POSTed verbatim (`application/dns-message`) and the response
  body is returned verbatim (client transaction ID untouched, validated ID+QR
  by `doh_http_parse_response`). Cache/blocklist path in front is unchanged.
- Endpoint default `https://cloudflare-dns.com/dns-query`; NVS `cfg/doh_enabled`
  (default 1 on PSRAM, 0 otherwise) and `cfg/doh_url`. Strict verification:
  `MBEDTLS_SSL_VERIFY_REQUIRED` + `esp_crt_bundle_attach` + hostname/SNI, never
  insecure. Provisioning keeps DoH idle (no upstream on the setup AP); it arms
  on station connect (same gate as auto-update) and disarms on Wi-Fi loss.
- Pool/queue/PSRAM: `doh_ctx` (4 conns, 16-job queue, 8-slot completion ring),
  worker stacks (12 KB), jobs and buffers in PSRAM via
  `xTaskCreatePinnedToCoreWithCaps` + `heap_caps_calloc(SPIRAM)`; global mbedtls
  allocator redirected to PSRAM with `esp_ptr_external_ram`-checked free.
  Internal-heap guard `DOH_MIN_FREE_HEAP_BYTES = 61440` (> 60 KB) before
  connecting/dispatching and after pool-open handshakes.
- Health/fallback: connect/TLS/HTTP/timeout failures close the connection,
  mark the pool unhealthy and serve the query from plain `1.1.1.1:53`
  (`doh_fallback`); exponential backoff 30 s -> 15 min, single probe, first
  success recovers. Saturated pool queues <= 250 ms (`DOH_QUEUE_WAIT_MS`) then
  falls back (queue expiry does not poison health).
- UDP integration (`src/dns_server.cpp`): `doh_udp_pending` table
  (`DOH_POOL_SIZE + DOH_QUEUE_DEPTH` = 20 slots in PSRAM) keeps the original
  query + client addr/ID; success sends the response verbatim and caches it;
  failure/expiry (16 s safety net) re-forwards the saved query through the
  shared `plain_forward()` path. TCP integration (`src/tcp_relay.cpp`): reads
  the full 2-byte-length-prefixed query, submits to DoH with a unique token
  (or plain upstream when inactive/unhealthy), wraps the verbatim response
  with the 2-byte length, and falls back to the plain TCP upstream on failure
  or the 16 s wait timeout.
- Stats/serial: `doh_ok`, `doh_err`, `doh_fallback`, `doh_conns` added to
  `/stats` JSON, serial `STATS`, the 10 s `[stats]` log and the site console
  line. `DOH_GET` -> `OK enabled=.. url=.. state=.. conns=.. ok=.. err=..
  fallback=..`; `DOH_SET <0|1> [url]` -> `OK saved`, errors `bad_enabled`,
  `bad_url`, `psram_required`, `nvs_write`. Documented in
  `docs/SERIAL_PROTOCOL.md`.
- 4 MB no-PSRAM boards (ESP32, C3, C3-OLED, C6) keep plain DNS only: DoH is
  compiled, default-off, no pool is allocated (`supported=false`) and
  `DOH_SET 1` returns `ERR psram_required`; the site feature-tier table marks
  DoH an 8 MB-board feature.
- Site: §07 DoH card (live ok/err/fallback/conns cells from STATS), §09 TLS-pool
  internals card + `[doh]` boot-log lines, §10 "Upstream privacy (DoH)" note
  (hides query names from the ISP and on-path observers, stops in-path
  tampering, moves trust to the provider, does NOT hide destination/SNI,
  anti-snooping not anonymity), troubleshooting row "DoH fallback engaged".
- Tests: `test_doh_proto` in `tests/test_host.c` covers URL parse/format
  (rejects http/userinfo/bad port/fragment), header builder, ID-preserving
  verbatim Content-Length + chunked parsing, wrong-ID/non-200/missing-length
  rejection, health machine healthy -> backoff 30 s..15 min -> recovered, and
  pool admission queue <= 250 ms -> fallback; serial verb parse for
  `DOH_GET`/`DOH_SET`. `make test` green.
- Build/verify: all six boards compiled (`build_matrix.py`, DoH compiled everywhere,
  pool only on PSRAM boards): C5 1,371,383 B, S3 1,200,895 B (both < 2,097,152 B slot);
  4 MB ESP32 1,220,856 B, C3 1,316,393 B, C3-OLED 1,343,493 B, C6 1,299,102 B (all
  < 1,703,936 B slot, default-off). `make test` green; `node --check docs/app.js` OK;
  headless docs check 0 console errors / 0 failed requests.
- Hardware bench pending on the C5: flash `app.bin`, confirm `doh_conns=4` after a
  query and internal heap free > 60 KB with the pool open, record cold/warm query
  latency from the `[doh] cold/warm query ok ms=..` logs, `DOH_GET`/`DOH_SET` round-trip
  (`DOH_SET 1` -> `ERR psram_required` on a 4 MB board), upstream-down
  fallback/backoff/recovery, and wire ID preserved verbatim. Never print or commit
  the board's NVS token.

## Fix: non-blocking boot Wi-Fi + no RTS reset after banner (2026-12-20)

- Symptom: native-USB boards (ESP32-C6 first reported; applies to C3/S3) reboot-loop
  with `rst:0x15 USB_UART_HPSYS` during the Wi-Fi join. `setup()` blocked in
  `wifi_connect()` (30 s `delay(200)` loop) before `loop()` ran, so the serial parser
  could not answer the site's PING probe; the site then pulsed RTS, which is a
  hardware reset on native-USB boards.
- Firmware (`esp-adblock.ino`): the blocking `wifi_connect()` was replaced by a
  non-blocking `wifi_start()` (mode/config/`WiFi.begin()` only) plus
  `g_sta_connecting`/`g_connect_started`. The serial parser runs from the first
  `loop()` iteration, so PING/STATS/WIFI_GET answer during the "connecting" phase
  (STATS returns the known heap/uptime/blocklist/DoH values; WIFI_GET shows the
  configured creds with ip 0.0.0.0 until an IP is assigned). `[ready]` is printed
  exactly once by `print_ready_once()` from the loop station transition after the
  link is up (or immediately in provisioning mode). After 30 s without a link the
  board emits `wifi_failed` + `prov_started` and falls back to the provisioning AP
  instead of blocking. `wifi_supervise()` is skipped while the boot join is in
  flight; the `wifi_connected` event/mDNS/DoH/auto-update arming moved to the loop
  transition (single source, no duplicate events).
- Site (`docs/app.js`): `seenFirmwareBanner` is set in `checkBannerLine()` (which
  also updates `#connBoard`). `fireProbe()` now refuses to pulse RTS once the
  firmware banner was seen, logging `board is alive (banner seen) but busy
  (likely connecting to Wi-Fi) — skipping hardware reset`; only a completely
  silent port (ROM bootloader / hard crash) gets the reset nudge. The flag resets
  in `teardownSerial()` and at the start of `connectConsole()`.
- Tests/build: `make test` green; all six boards compiled: C5 1,369,601 B,
  S3 1,199,267 B (< 2,097,152 slot); ESP32 1,219,236 B, C3 1,316,103 B,
  C3-OLED 1,343,205 B, C6 1,297,316 B (< 1,703,936 slot). `node --check docs/app.js`
  OK; headless mocked-Web-Serial check: banner seen -> 0 RTS pulses + skip log +
  `connBoard=XIAO ESP32-C6`, silent port -> 1 RTS pulse (regression kept).
- Hardware bench pending on the C6: flash -> banner -> `[wifi] connecting...` ->
  site logs the skip message and does NOT pulse RTS -> `EVENT wifi_connected` ->
  `[ready]` -> PING answers, no reboot loop. C5 regression re-check, and a
  genuinely frozen board (no banner) must still get the RTS pulse.

## Console UX + docs consistency audit (2026-12-20)

- Connection label is one-way/explicit (`docs/app.js`): port open -> `connecting` +
  "115200 baud · waiting for board"; first `OK` -> `connected` + "115200 baud · live";
  `EVENT wifi_connected` -> "Wi-Fi · <ip>"; provisioning detected -> "provisioning ·
  esp-adblock-setup"; teardown/disconnect -> `disconnected` + "no port". The transient
  waiting string is never stored in `currentPortLabel` nor reused once connected.
- DoH console row is capability-gated on the connected board (runtime `STATS
  psram_free > 0`, board metadata only as a pre-STATS guess): 8 MB boards show live
  "DoH: ok=.. err=.. fallback=.. conns=.. · endpoint <url>" (`DOH_GET` added to the
  probe sequence for the URL); 4 MB no-PSRAM boards show only the dim note "DoH
  upstream not available on this board (4 MB flash / no PSRAM) — upstream is plain
  DNS 1.1.1.1:53." with `n/a` cells and no zeroed counters; the row is hidden while
  disconnected. `ERR psram_required` from `DOH_SET` raises an explicit warning toast.
- Docs audit: user-facing counts now the current published tiers (standard 222,631 =
  1,781,064 B; max 354,473 = 2,835,800 B) across site/README/AGENTS/SERIAL_PROTOCOL;
  §12 v1.0.0 release stays historical (87,677 + blocklist-2026-12-16.bin). C6 is
  documented as 4 MB / no PSRAM / single-app / blocks 0x1B0000 everywhere; OLED is
  72×40 (0.42") SSD1306 0x3C SDA5/SCL6; cache entry corrected to 512×544 B (272 KB);
  §03 app-size labels match current manifests (~1.20–1.37 MB); §05 PROTOCOL REFERENCE
  gains HOSTNAME_GET/SET and full STATS/WIFI_GET shapes; §07 notes the monthly CI
  publish + weekly board pull; DoH privacy/fallback, `.local`, provisioning-console,
  413-on-4MB, cable and IP-collision rows verified.
- Verify: `node --check docs/app.js`; headless mocked-Web-Serial console (8 MB live
  DoH counters + endpoint, 4 MB dim note + `n/a` cells + psram_required toast, label
  "115200 baud · live" while connected, provisioning label, row hidden on disconnect);
  390 px viewport with no horizontal overflow; 0 console errors.
- Commit: `fix(web): live connection label, capability-gated DoH row, full docs
  consistency audit`.

## Hardware sign-off update (2026-12-20)

- ESP32-C3 SuperMini and XIAO ESP32-C6 are now **hardware tested** (green pill on the
  site, `hardware tested` in README/AGENTS). ESP32-C5 stays shipping/tested;
  ESP32 Dev Module, C3-OLED and ESP32-S3 Dev Module still await sign-off, so v1.1.0
  remains gated on those three. No release or tag was created; the only published
  release is v1.0.0.
- README refreshed end to end against the current firmware: two provisioning paths
  (USB serial WIFI_SET/WIFI_SET_STATIC and the soft-AP portal, both live on fresh
  boards), current tier counts/bytes, per-board `blocks` offsets, DoH/auto-update
  defaults and privacy wording, full serial verb list, mDNS, source layout and host
  test coverage. Site/docs counts cross-checked against
  `docs/firmware/lists/{standard,max}/list-manifest.json`; the historical §12
  v1.0.0 release section (87,677 + blocklist-2026-12-16.bin) is untouched.
