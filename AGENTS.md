# AGENTS.md — ESP-Adblock Project Bible

> Every future session MUST read this file first and keep it updated as milestones land.

WHAT: DNS-sinkhole ad-blocker on ESP32. Universal credential-free binary; in-browser flash +
USB-serial console + soft-AP provisioning; token-gated live blocklist upload over HTTP.
REPO/DEPLOY: root /Users/naminda/antigravity/esp-adblock; GitHub coconut-is-tasty/esp-adblock;
Pages = main /docs -> https://coconut-is-tasty.github.io/esp-adblock/. Agents COMMIT but NEVER
push/tag/release; print those commands for the human.
MILESTONES: M1/M2 DNS core (UDP+TCP :53, ESPH memory-mapped hash-set, PSRAM cache 512x536B on 8MB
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
release cadence + ~9.2 MB/publish repo-growth + future Pages-from-Actions note).
BLOCKLIST: standard 222,415 domains = 1,779,336 B (16-byte header + 222,415 x 8); max 354,360 =
2,834,896 B (8 MB boards only; 4 MB boards reject it). Manifest records distribution_license=GPL-3.0
and corresponding_source per tier. Shared bins: docs/firmware/lists/{standard,max}/blocklist.bin.
Upload limits: blocks region 8 MB = 0x5F0000 = 6,225,920 B (5.94 MiB); 4 MB = 0x250000 = 2,424,832 B
(2.31 MiB); `board_config` blocks_bytes + runtime s_part->size.
BOARD MATRIX (authoritative = partitions CSVs + docs/firmware/<id>/manifest.json):
 esp32c5 XIAO ESP32-C5 | 8M/8M PSRAM | native USB | boot 0x2000 | OTA | blocks 0x210000 (5.94MB) | SHIPPING+TESTED
 esp32   ESP32 Dev Module | 4M/no PSRAM | UART CP210x/CH340 | boot 0x1000 | single-app | blocks 0x1B0000
 esp32c3 C3 SuperMini | 4M/no PSRAM | native USB | boot 0x0 | single-app | blocks 0x1B0000
 esp32c3o C3 SuperMini OLED | same as c3 + OLED (see corrected panel spec below)
 esp32c6 XIAO ESP32-C6 | 4M/no PSRAM | native USB | boot 0x0 | single-app | blocks 0x1B0000
 esp32s3 S3 Dev Module | 8M/8M PSRAM | native USB | boot 0x0 | OTA | blocks 0x210000
 Non-C5 = compile/host-verified only, AWAITING hardware sign-off; v1.1.0 gated on sign-offs.
WEBSITE: docs/index.html + styles.css + app.js, no build step. Flasher: esptool-js 0.7.1 pinned
(unpkg -> jsdelivr fallback), manifest-driven (firmware/<id>/manifest.json); fileArray data MUST be
new Uint8Array(buf) (a binary string throws "File 1 data must be a Uint8Array"); chip autodetect via
loader.chip.CHIP_NAME -> CHIP_FAMILY (keep esp32c3o when detected family is ESP32-C3). Console: ONE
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
invalid keys). C5 regression guard: custom8 offsets + 512-entry cache + 222,415 standard count + serial grammar
unchanged; app.bin < 2MB.
CONVENTIONS: commit msgs "Mx: ..." / "fix(web): ..."; secrets.h gitignored, never staged; .gitignore
allows docs/*.css/js + docs/firmware/<id>/*.bin + manifest.json; never edit the site to hide a
manifest mismatch (fix the build matrix); never push/tag/release.
HARDWARE: XIAO ESP32-C5 on desk (tested). ESP32-C3 SuperMini OLED owned/incoming (corrected spec
below). Other boards not yet owned.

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
- Hardware bench pending on the desk C5: flash new `app.bin`, confirm `STATS blocklist=222415`,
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
  `blocklist=222415`, no TWDT error.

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
  2.83 MB x2); future option is Pages-from-Actions artifact deployment instead of committing
  every monthly binary.
- Phase 2/M9b has NOT started yet (pause between phases); lead commit:
  `M9a: scheduled blocklist refresh CI (validate weekly, publish monthly) with anomaly gate +
  prev rotation + list manifests`.

## Verified baseline (Step 0, 2026-12-18)

- Working tree clean on `main`, level with `origin/main` (0 ahead / 0 behind, `git status -sb` = `## main...origin/main`).
- Tag `v1.0.0` exists locally and on `origin`, pointing at `ec59a3d` (M6: per-device upload token, canary --exclude, v1.0.0 release prep).
- Current HEAD before M7c: `17083ba fix(web): align site BOARDS/static text to per-board manifests ...; finish M7 site integration`.
- `main` has not been pushed ahead of origin; M7/M7b/M7c commits are local until the human pushes.
