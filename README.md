<div align="center">

![Header](https://capsule-render.vercel.app/api?type=waving&color=gradient&customColorList=1,2,4,5,10,11,12,14,15,20,21,24,28&height=200&section=header&text=ESP%20Adblock&fontSize=70&animation=twinkling&fontAlignY=35&desc=A%20Custom%20DNS%20Sinkhole%20for%20ESP32%20Family&descAlignY=60&descAlign=50)

![Typing SVG](https://readme-typing-svg.demolab.com?font=Fira+Code&pause=1000&color=00FF00&center=true&vCenter=true&width=435&lines=Blocking+ads+at+the+DNS+level;Lightweight+and+fast;Runs+on+XIAO+ESP32-C5+and+5+more+boards;No+Pi+required!)

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](#-license)
[![Platform: ESP32 Family](https://img.shields.io/badge/Platform-ESP32%20Family-blue.svg)](#-hardware-requirements)
[![Boards: 6](https://img.shields.io/badge/Boards-6%20ESP32%20targets-00e676.svg)](#multi-board-support)
[![Framework: Arduino / ESP-IDF](https://img.shields.io/badge/Framework-Arduino%20%2F%20ESP--IDF-green.svg)](#-architecture)
[![Live site](https://img.shields.io/badge/site-coconut--is--tasty.github.io%2Fesp--adblock-brightgreen.svg)](https://coconut-is-tasty.github.io/esp-adblock/)
[![In-browser flasher](https://img.shields.io/badge/flasher-in--browser-00b0ff.svg)](https://coconut-is-tasty.github.io/esp-adblock/#install)
[![Serial console](https://img.shields.io/badge/serial%20console-00e676.svg)](https://coconut-is-tasty.github.io/esp-adblock/#console)

**🌐 Live site & browser flasher: <https://coconut-is-tasty.github.io/esp-adblock/>** —
flash, configure and monitor the board from one browser tab.

**A from-scratch DNS sinkhole for the ESP32 family.** Hardware-tested on the Seeed
XIAO ESP32-C5, ESP32-C3 SuperMini and XIAO ESP32-C6; the ESP32 Dev Module,
ESP32-C3 SuperMini OLED and ESP32-S3 Dev Module compile and pass host tests while
awaiting hardware sign-off. No dnsmasq, no Pi-hole, no third-party
libraries, no extra TLS libraries. One non-blocking `select()` loop, an mmap'd sorted FNV-1a
blocklist (778k-entry capacity; the shipped standard tier holds 222,631 domains), and a
TTL-aware LRU cache in PSRAM (or SRAM LRU fallback).

</div>

---

## 🚀 Features

- **DNS sinkhole** — UDP :53 answers blocked names instantly: `A → 0.0.0.0`,
  `AAAA → ::`, everything else (incl. `HTTPS`/type 65) → `NOERROR/NODATA`.
- **778k domain capacity** — sorted 64-bit FNV-1a hashes in the `blocks` partition,
  binary-searched over an `mmap` mapping with **zero heap** in the hot path; the
  shipped standard tier uses 222,631 entries.
- **PSRAM LRU cache** — 512 raw-response entries on 8 MB boards (96-entry SRAM LRU
  otherwise) honoring the real answer TTL, keeping the internal SRAM budget tiny.
- **Safe forwarding** — every query gets a unique wire ID; replies are relayed
  with the client's original transaction ID restored (no cross-talk under load).
- **TCP:53 relay** — full upstream TCP with 2-byte length prefix, so truncated
  (`TC=1`) responses still work.
- **LAN upload API** — swap the blocklist over plain HTTP (`X-Blocklist-Token`),
  written to flash under a lookup mutex (`munmap → erase → write → re-mmap`).
- **HTTPS blocklist auto-update (M9b)** — the board fetches the published `standard`
  `list-manifest.json` + `blocklist.bin` over strict HTTPS (ESP CA bundle, full
  certificate validation, no insecure mode), compares SHA-256 with NVS
  `installed_sha`, installs through the same streaming flash path as `/upload`,
  runs an embedded must-resolve self-test, and rolls back to `blocklist.prev.bin`
  on failure. Weekly by default on PSRAM boards (off on no-PSRAM), with manual
  `UPDATE_CHECK` / `UPDATE_NOW` / `LIST_ROLLBACK` serial verbs and a site card.
- **DoH upstream (M10b, 8 MB PSRAM boards)** — clean queries are forwarded
  verbatim over a pool of 4 persistent strict-TLS HTTPS connections (ESP CA
  bundle, SNI + hostname check, no insecure mode, TLS session resumption) to
  `https://cloudflare-dns.com/dns-query` (override with `DOH_SET`), one query
  in flight per connection. Saturation queues up to 250 ms, then falls back
  automatically to plain `1.1.1.1:53`; failures mark the pool unhealthy with
  exponential backoff 30 s → 15 min and recover on the first successful probe.
  Default on for PSRAM boards; 4 MB boards keep plain DNS only (`DOH_SET 1`
  returns `ERR psram_required`). It hides query names from your ISP and blocks
  on-path tampering, but moves trust to the DoH provider and does not hide the
  destination/SNI — anti-snooping, not anonymity.
- **mDNS / DNS-SD discovery (M10a)** — the board answers at
  `http://esp-adblock.local:8080` (A + AAAA; also on the setup AP), advertises
  `_http._tcp` port `8080` with TXT `board=<id>` / `ver=M6`, and the label is
  configurable via `HOSTNAME_GET` / `HOSTNAME_SET` (NVS `cfg/hostname`).
- **Hardened** — task watchdog, Wi-Fi-loss reconnect + restart, daily reboot.
- **Firefox DoH killer** — `use-application-dns.net → NXDOMAIN` automatically.
- **Suffix matching** — blocking `doubleclick.net` also blocks
  `ads.doubleclick.net`, but a bare TLD (`com`, `net`) is **never** blocked.

---

## 🛠️ Hardware Requirements

Flagship reference build (shipping & tested): Seeed **XIAO ESP32-C5** (`ESP32-C5HR8`).

| Item | Detail |
|---|---|
| **Board** | Seeed **XIAO ESP32-C5** (`ESP32-C5HR8`) — single-core RISC-V @ 240 MHz |
| **Memory** | 8 MB flash, 8 MB PSRAM (QUAD @ 80 MHz), 384 KB SRAM |
| **Radio** | Dual-band Wi-Fi 6 |
| **Cable** | **USB-C data cable** (charge-only cables won't enumerate the serial port) |
| **Antenna** | Bundled u.FL is **2.4 GHz only**; 5 GHz needs a dual-band u.FL antenna |

> ⚠️ The sinkhole is a **2.4 GHz** STA by default. No Ethernet MAC — wired would
> require an SPI W5500 (out of scope).

### Multi-board support

One source tree builds for **six boards** via `tools/build_matrix.py` (FQBN options
are discovered from the core, not hardcoded). **Awaiting hardware sign-off:** ESP32
Dev Module, C3-OLED and ESP32-S3 Dev Module. **Hardware-tested:** XIAO ESP32-C5
(shipping), ESP32-C3 SuperMini and XIAO ESP32-C6. Flash any target from the live site:
**<https://coconut-is-tasty.github.io/esp-adblock/#flash>**.

| Board id | FQBN base | Flash | PSRAM | USB | Bootloader | Cores | OLED | Status |
|---|---|---|---|---|---|---|---|---|
| `esp32c5` | `XIAO_ESP32C5` | 8 MB | 8 MB | native | `0x2000` | 1 | no | shipping · tested |
| `esp32` | `esp32` | 4 MB | none | UART bridge | `0x1000` | 2 | no | awaiting hardware sign-off |
| `esp32c3` | `esp32c3` | 4 MB | none | native CDC | `0x0` | 1 | no | hardware tested |
| `esp32c3o` | `esp32c3` | 4 MB | none | native CDC | `0x0` | 1 | 0.42" 72×40 SSD1306 · I2C 0x3C · SDA GPIO5 · SCL GPIO6 | awaiting hardware sign-off |
| `esp32c6` | `XIAO_ESP32C6` | 4 MB | none | native CDC | `0x0` | 1 | no | hardware tested |
| `esp32s3` | `esp32s3` | 8 MB | 8 MB | native CDC | `0x0` | 2 | no | awaiting hardware sign-off |

- **8 MB boards** (`esp32c5`, `esp32s3`) use `custom8.csv`: app 2 MB @0x10000,
  `blocks` 5.94 MB @0x210000 (222,631-domain standard list; the optional max
  tier holds 354,473 domains in 2.84 MB), 512-entry PSRAM cache.
- **4 MB boards** (`esp32`, `esp32c3`, `esp32c3o`, `esp32c6`) use `custom4.csv`:
  single-app 1.625 MB @0x10000, `blocks` 2.31 MB @0x1B0000 (~303k capacity,
  73.5% filled by the 222,631-domain standard list; max is rejected). No
  PSRAM ⇒ the DNS cache falls back to a 96-entry SRAM LRU (size follows the
  **actual detected** PSRAM at runtime).
- **C3-OLED corrected panel (M7c):** the `esp32c3o` target drives a **0.42 inch
  72×40 SSD1306** on **I2C 0x3C, SDA GPIO5, SCL GPIO6** — not the earlier oversized assumption. The driver
  uses 5 pages × 72 columns, GDDRAM column offset 28, multiplex 0x27, and the
  u8g2 `SSD1306_72X40_ER` init sequence; a tight 5×7 font fits a 13-char IPv4
  and shows brand / IP / blocked / queries. The OLED task reads stats snapshots
  and never takes the lookup mutex; OLED code is compiled out on non-OLED boards.
- **Native-USB boards** enable USB-CDC-on-boot so the serial console works; the
  classic ESP32 uses the UART bridge (DTR/RTS bootloader entry via esptool-js).
- **M7 notes:** M7a added `src/board_config.*`, PSRAM-optional cache sizing,
  `partitions/custom4.csv`, `src/oled.*`, and `tools/build_matrix.py`; M7b added
  the manifest-driven in-browser flasher, board selector, chip autodetect (keeps
  the C3-OLED target for ESP32-C3), `connBoard`, and the token row. M7c corrected
  the C3-OLED panel to 72×40 (0.42 inch) and synced site/README strings.
- Build all boards: `python3 tools/build_matrix.py` (or `--board <id>`) →
  `docs/firmware/<board>/` + `manifest.json`; shared compiled tiers live in
  `docs/firmware/lists/{standard,max}/blocklist.bin` and manifests reference
  `../lists/standard/blocklist.bin`. The web flasher reads the manifest and
  auto-detects the chip after Connect. `build_matrix.py` asserts
  partition-table fit, app slot fit, and blocklist capacity per board; `release/`
  holds the frozen v1.0.0 artifacts.

---

## 🏗️ Architecture

```
              LAN clients
   ┌──────────────┐  UDP :53            ┌───────────────────────┐
   │ phone/PC/... │────────────────────▶│  XIAO ESP32-C5        │
   └──────────────┘                     │                       │
                                        │  select() event loop  │
                                        │   │                   │
        ┌───────────────────────────────┤   ├─ parse (pure C)   │
        │                               │   │                   │
        │  blocked? ──yes──▶ forge reply│   │  (A=0.0.0.0,      │
        │       │                │      │   │   AAAA=::,        │
        │       │                ▼      │   │   else NODATA)    │
        │       no            client ◀──┘   │                   │
        │       │                           │  cache (PSRAM LRU)│
        │       ▼                           │                   │
        │  DoH pool (4 TLS conns, 8 MB)   │  blocklist (mmap  │
        │  else plain ──▶ 1.1.1.1:53        │   binary search)  │
        │       ▲              │            └───────────────────┘
        │       └─ verbatim reply (client ID preserved)
```

### Partition table (`custom8`, 8 MB flash)

Installed as `partitions/custom8.csv` → core `tools/partitions/custom8.csv`, plus
`partitions/boards.local.txt` next to `boards.txt`. Adds the menu entry
**"Custom 8MB (2MB app / 5.9MB blocks)"**.

```
# Name,   Type, SubType, Offset,   Size
nvs,      data, nvs,     0x9000,   0x5000,     # 20K  (does NOT contain 0xE000)
otadata,  data, ota,     0xE000,   0x2000,     # 8K   <- boot_app0.bin lands here
app0,     app,  ota_0,   0x10000,  0x200000,   # 2MB  (upload.maximum_size=2097152)
blocks,   data, 0x84,    0x210000, 0x5F0000,   # 6080K = 6,225,920 B -> 778,238 hashes
```

Ends exactly at `0x800000` (8 MB), verified with `gen_esp32part.py`.

**Why `ota_0`, not `factory`:** Arduino's flash recipe *always* writes
`boot_app0.bin` at `0xe000`. That binary stores **`ota_seq = 1`**, which ESP-IDF
maps to **slot 0 = `ota_0`**. A single `ota_0` slot boots correctly with no
`ota_1` (identical to the stock `no_ota` scheme). A previous `nvs=0x6000` would
have spanned `0x9000..0xF000`, *containing* `0xE000` and corrupting NVS on every
upload — fixed to `0x5000`.

**Toolchain (zero downloads):** the Arduino IDE bundles `arduino-cli`; core
**esp32 3.3.12** (ESP-IDF **5.5.5** underneath). Host tests use system `cc`.

```sh
CLI="/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli"
```

---

## 📖 Step-by-Step Guide

### 1️⃣ Flash the firmware

```sh
cd esp-adblock
cp secrets.example.h secrets.h          # required to compile; defaults are fine (Wi-Fi/token are runtime)

CLI="/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli"
FQBN="esp32:esp32:XIAO_ESP32C5:FlashSize=8M,PartitionScheme=custom8,PSRAM=enabled"

"$CLI" compile --fqbn "$FQBN" --output-dir out esp-adblock
"$CLI" upload  --fqbn "$FQBN" --port /dev/cu.usbmodemXXXX esp-adblock
```

> Multi-board builds: use the browser flasher at
> <https://coconut-is-tasty.github.io/esp-adblock/#flash> or
> `python3 tools/build_matrix.py --board <esp32c5|esp32|esp32c3|esp32c3o|esp32c6|esp32s3>`
> to generate that board's bins + manifest.
>
> First time only: copy `custom8.csv` into the core's `tools/partitions/` and
> `boards.local.txt` next to `boards.txt`, then **restart the Arduino IDE** so the
> "Custom 8MB" menu entry appears. (M7 `build_matrix.py` uses the repo's
> `partitions/` CSVs directly.)

### 2️⃣ First-time setup (Wi-Fi provisioning — no rebuild)

The firmware ships with **no baked Wi-Fi credentials**, so the same binary works
on any network. On first boot (or after a reset) it starts the setup portal and
keeps everything else running (USB serial console, DNS :53, admin :8080) while it
waits for credentials. Two ways in:

**Path 1 · USB serial console (fastest at a desk).** Connect the console at
115200 baud and send:

```
WIFI_SET "YourNetwork" "your-password"
```

or, for static addressing:

```
WIFI_SET_STATIC "YourNetwork" "your-password" 192.168.1.53 192.168.1.1 255.255.255.0
```

The board saves to NVS and joins the network without a reboot
(`EVENT wifi_connected ip=...`). The admin server is also reachable at
`http://esp-adblock.local:8080` (mDNS) once you are on the same LAN.

**Path 2 · Soft-AP setup portal (headless / phone).**

1. **Power the board** over USB. The serial log prints
   `[prov] AP SSID: esp-adblock-setup (OPEN)  http://192.168.4.1`.
2. On your **phone/laptop**, join the open Wi-Fi network **`esp-adblock-setup`**
   (it is open — safe because it's a local, internet-less AP with no LAN path).
3. Open **http://192.168.4.1** (or **http://esp-adblock.local**) in a browser.
4. Enter your **Wi-Fi name + password** (and optionally tick *Use static IP* and
   fill IP / gateway / mask). Submit.
5. The device saves the settings to NVS and switches straight to station mode
   (the setup AP shuts down; no reboot needed). The serial log emits
   `EVENT wifi_connected ip=x.x.x.x` once it has joined your network.

> Plain HTTP on the setup AP is intentional and safe: it's your own browser
> talking to the board inches away over a local hotspot. It is **not** the LAN
> upload endpoint.

**Re-provision later** (change Wi-Fi without reflashing):
- **Software:** `curl http://<device-ip>:8080/reset-wifi` — clears creds and
  reboots straight into setup mode.
- **Hardware:** hold the **BOOT** button during reset, **or** press+hold it for
  **>5 s** while running — same effect.

### 3️⃣ Build & flash the blocklist

```sh
# build the standard tier (cached sources reused; add --fetch to refresh them)
python3 tools/make_blocklist.py --tier standard --prefer-cache
#   If your Python lacks CA certs (common on macOS framework builds):
#   python3 tools/make_blocklist.py --tier standard --fetch --insecure

# flash to the "blocks" partition: 0x210000 on 8 MB boards, 0x1B0000 on 4 MB boards
esptool.py --port <X> --chip esp32c5 --before no_reset \
    write_flash 0x210000 blocklist.bin
```

`blocklist.bin` layout (little-endian): `char magic[4]="ESPH"; u32 version;
u32 count; u32 reserved;` then `count × uint64` sorted hashes from offset **16**.
On boot the firmware validates the magic and clamps
`count <= (part->size-16)/8`; on failure it falls back to the embedded seed list.
**Swap = re-flash the `blocks` partition (0x210000 on 8 MB boards, 0x1B0000 on 4 MB boards), no firmware rebuild.**

### 4️⃣ Point your network at it

Set the ESP-Adblock as the DNS server (see [Configuration](#️-configuration)):

- **Router → DHCP option 6** = the ESP-Adblock's static IP.
- Keep the ESP-Adblock's **static IP outside the DHCP pool**.
- Disable **IPv6 RA/DHCPv6 DNS**, **Android Private DNS**, and browser **DoH**
  (the `use-application-dns.net` canary handles Firefox automatically).
- For hardcoded resolvers (Chromecast/IoT → 8.8.8.8), add a router **DNAT rule**
  redirecting outbound `:53` to the ESP-Adblock.

---

## 🧪 Testing

### `dig` acceptance checks

```sh
dig @<ip> doubleclick.net +short        # → 0.0.0.0
dig @<ip> example.com +short            # → real IP
dig @<ip> AAAA doubleclick.net +short   # → ::
dig @<ip> TYPE65 doubleclick.net +short # → empty (NODATA)
dig @<ip> use-application-dns.net       # → NXDOMAIN
```

### Admin HTTP endpoints (`:8080`, no TLS, trusted LAN)

```sh
curl http://<ip>:8080/stats
curl -X POST --data-binary @blocklist.bin \
     -H 'X-Blocklist-Token: <device-token>' \
     http://<ip>:8080/upload
curl http://<ip>:8080/reset-wifi      # clear Wi-Fi creds + reboot to setup AP
```

`GET /stats` returns JSON: `queries, blocked, forwarded, forwarded_ok, cached,
errors, blocklist, heap_free, psram_free, psram_total, uptime_ms, last_check_at,
last_result, installed_sha, doh_ok, doh_err, doh_fallback, doh_conns`.
`POST /upload` validates the 16-byte ESPH header (magic, version, count/length,
capacity against this board's `blocks` region) **before** erasing flash, then streams
the body in 4 KB chunks through a flat few-KB buffer while holding the lookup mutex
(DNS answers pause roughly 10–30 s during a swap). On success it records the image
SHA-256 as `installed_sha` for the auto-updater. Standard fits all six boards; max
(2.84 MB) fits 8 MB boards only and is rejected with HTTP `413` naming the limit on
4 MB boards.

The USB-serial line protocol ([docs/SERIAL_PROTOCOL.md](docs/SERIAL_PROTOCOL.md))
exposes `STATS` with the same fields plus `UPDATE_CHECK` / `UPDATE_NOW` /
`LIST_ROLLBACK` (async `OK started` + `EVENT update_result ...`),
`AUTOUPD_GET` (`OK enabled=<0|1> interval_h=<n> busy=<0|1>`),
`AUTOUPD_SET <0|1> <interval_h>` (1–8760 h, `OK saved`), `DOH_GET`
(`OK enabled=.. url=.. state=.. conns=.. ok=.. err=.. fallback=..`),
`DOH_SET <0|1> [url]` (`OK saved`; 8 MB boards only for enabling, 4 MB boards
return `ERR psram_required`), `HOSTNAME_GET` (`OK hostname=<label>`) and
`HOSTNAME_SET <label>` (`OK saved hostname=<label>`).
Auto-update is enabled by default on PSRAM boards (weekly, first check ~30 s after
boot) and disabled by default on no-PSRAM boards; manual update commands still run
when the scheduled task is disabled.

### Load / soak test (stdlib only)

```sh
python3 tools/load_test.py <ip> --count 1000 --workers 50
python3 tools/load_test.py <ip> --duration 24h          # 24-hour soak
```

Reports p50/p95 latency for blocked vs forwarded, and **fails loudly** on any
transaction-ID crossing or timeout.

### Host unit tests

```sh
make test        # system clang; pure-C modules only, no Arduino headers
```

Covers FNV anchor + host/device parity, normalization, parser rejection (opcode,
QDCOUNT, compression pointer), reply forging (A/AAAA/HTTPS/NODATA/NXDOMAIN),
suffix walk (bare-TLD safety), header validation, TTL scan, upload validation,
SHA-256 vectors, manifest parsing/compare, artifact size/SHA mismatch,
must-resolve self-test pass/fail, rollback selection, DoH URL/HTTP-response
parsing with verbatim ID-preserving bodies, DoH health/admission policy,
hostname validation/NVS round-trip, board config/LRU sizing, and the serial
verbs; Python pipeline tests cover tier builds, publish gates/rotation, and
generated embedded/must-resolve tables.

---

## ⚙️ Configuration

### Wi-Fi (runtime — no rebuild)
Wi-Fi credentials are **provisioned at runtime** and stored in NVS (namespace
`wifi`: `ssid`, `pass`, `use_static`, `ip`, `gw`, `mask`). You do **not** edit
`secrets.h` for Wi-Fi. See [First-time setup](#2️⃣-first-time-setup-wi-fi-provisioning--no-rebuild).

> 🔐 **The setup AP (`esp-adblock-setup`) is open on purpose.** It has no internet
> path and no route to your LAN — only the browser a few inches away — so a
> password would add friction without adding security. Once joined, the device is
> a normal STA on your network.

### `secrets.h` (git-ignored — copy from `secrets.example.h`)

| Define | Purpose |
|---|---|
| `ESPHOLE_UPLOAD_TOKEN` | Legacy fallback token for `X-Blocklist-Token`; the board generates its own per-device NVS token on first boot and the baked default is rejected once set |
| `ESPHOLE_DEFAULT_SSID` / `_PASS` / `_STATIC` / `_IP` / `_GW` / `_MASK` | **Optional** last-resort fallback, used only when NVS is empty. Leave undefined for pure runtime provisioning. |

The firmware **boots and runs with no credentials compiled in** — it starts the
setup portal while the serial console stays available for `WIFI_SET`.

The plain upstream fallback is `1.1.1.1:53` (override with `-DESPHOLE_UPSTREAM_IP="x.x.x.x"`).
On 8 MB PSRAM boards DoH to `https://cloudflare-dns.com/dns-query` is the default upstream
(strict TLS; change or disable it with `DOH_SET <0|1> [url]`), with automatic fallback to
plain DNS when the TLS pool is unhealthy. 4 MB boards use plain DNS only.

> **Hardening:** task watchdog (30 s), Wi-Fi reconnect every 20 s → restart after
> 5 min offline, daily reboot fallback. Stats are RAM-only; flash is written only
> for NVS settings and blocklist installs (`/upload` or the HTTPS auto-updater).

> **Known limitations:** same-origin ads (YouTube / Twitch / Spotify) are served
> from the content domain and are not blockable by DNS. Admin server has no TLS —
> keep it on a trusted LAN.

---

## 🔄 Blocklist Release Cadence

Refreshes run from `.github/workflows/refresh-blocklists.yml` (Python stdlib only):

- **Weekly validation** — `cron: '0 5 * * 1'` (Mondays 05:00 UTC), plus every pull
  request touching `tools/**` or `lists/**`. The validate job checks out the repo,
  fetches every source **fresh** (no cache, `--refresh`), builds both tiers and runs all
  guards: capacity, must-resolve, declared count ≥95% of the source header, and
  wildcard (`*.` / `+.`) format-drift rejection. It never commits. On failure the
  workflow fails (normal GitHub notifications) and writes a job summary naming the
  failing source/guard so a rogue source is caught early.
- **Monthly publish** — `cron: '0 5 1 * *'` (1st of the month, 05:00 UTC), or manual
  **Actions → Refresh blocklists → Run workflow** with `publish=true`. After the fresh
  fetch/build and guards, publish-safety gates run:
  - If a tier's new count deviates **more than 15%** from its currently published
    count, publish is aborted and a GitHub issue titled
    `blocklist count anomaly: <tier>` is opened (or updated) with the old/new counts,
    deviation, and per-source contributions. A source going empty or rogue never
    ships silently.
  - Must-resolve, capacity, or format/count guards failing likewise abort publish and
    open/update an issue; nothing is committed.
  - On success the workflow rotates
    `docs/firmware/lists/<tier>/blocklist.bin` → `blocklist.prev.bin`, writes the new
    `blocklist.bin` and `docs/firmware/lists/<tier>/list-manifest.json`
    (`tier`, `count`, `bytes`, `sha256`, `published_at`, `prev_sha256`,
    `sources`: `name`, `version`, `sha256`, `contributed`), refreshes
    `lists/manifest.json` provenance, commits and pushes to `main` (which triggers the
    existing Pages deploy).
- **Permissions / secrets** — the publish job requests `contents: write` and
  `issues: write` and uses the automatic `GITHUB_TOKEN`; enable **Settings → Actions →
  General → Workflow permissions → Read and write permissions**. If `main` is
  protected, create a fine-grained PAT repository secret named
  `BLOCKLIST_PUBLISH_TOKEN` (Contents + Issues read/write); the workflow prefers it
  when present.
- **Manual dispatch** — `publish=false` (default) runs validation only; `publish=true`
  runs the full monthly publish path with the same safety gates.
- **Local hooks** — `tools/make_blocklist.py --tier <tier> --publish-dir DIR` performs
  the prev rotation and writes `list-manifest.json`; `--prev-count FILE` takes a JSON
  map (`{"standard": N, "max": N}`) and aborts on a >15% count anomaly before writing
  outputs.
- **Repo-growth note** — each publish commits both new tiers plus their rotated
  `prev` copies: roughly **9.2 MB per publish** (standard 1.78 MB × 2 + max 2.84 MB ×
  2), on top of git history. A future option is to publish Pages from a GitHub Actions
  artifact/deployment instead of committing every monthly binary, keeping the git repo
  small.

---

## 📂 Source layout

```
esp-adblock/
  .github/workflows/refresh-blocklists.yml  weekly validate + monthly publish CI
  esp-adblock.ino            Wi-Fi STA/provisioning + boot reporting (C++)
  secrets.example.h       upload token + optional DEFAULT_* fallbacks (copy to secrets.h)
  partitions/custom8.csv  8 MB OTA partition table (C5 / S3)
  partitions/custom4.csv  4 MB single-app partition table (ESP32 / C3 / C3-OLED / C6)
  partitions/boards.local.txt
  src/
    board_config.[ch]     per-board flash/PSRAM/USB/boot/OLED panel description
    oled.[ch]             minimal SSD1306 72x40 I2C driver (esp32c3o only)
    hash.[ch]             pure C17 FNV-1a 64 + qname normalize
    dns_parser.[ch]       pure C17 parse, forge, min-TTL scan
    blocklist_lookup.[ch] pure C17 header validate + binary search + suffix walk
    flash_upload.[ch]     pure C17 upload validation + erase plan
    embedded_list.[ch]    generated M1 seed hashes
    blocklist_store.[ch]/.cpp  device glue (mmap + mutex + safe streaming install)
    update_verify.[ch]    pure C17 SHA-256, manifest parse, update decision, self-test, rollback select
    must_resolve.[ch]     generated embedded must-resolve self-test names (lists/must_resolve.txt)
    auto_update.[ch]/.cpp device glue: strict HTTPS manifest/artifact fetch, task, self-test rollback
    doh_proto.[ch]       pure C17 DoH URL/HTTP-response/health/admission helpers
    doh.[ch]/.cpp        device glue: 4-connection strict-TLS DoH pool + plain fallback
    hostname.[ch]        pure C17 mDNS label validation + NVS store
    mdns_adv.[ch]/.cpp   device glue: mDNS/DNS-SD responder (LAN + setup AP)
    serial_proto.[ch]     pure C17 serial line parser (v1 + update/DoH/hostname verbs)
    serial_cmd.[ch]/.cpp  device glue: USB-serial command dispatch + EVENT lines
    dns_server.[ch]/.cpp       device glue (lwIP select loop, pending table, PSRAM LRU)
    tcp_relay.[ch]/.cpp   device glue: TCP:53 relay (bounded, non-blocking)
    admin_http.[ch]/.cpp  device glue: :8080 /stats + /upload + /reset-wifi
    wifi_creds.[ch]/.cpp  device glue: NVS Wi-Fi credential store
    upload_token.[ch]/.cpp  device glue: per-device NVS upload token (cfg/token)
    provision.[ch]/.cpp   device glue: soft-AP + :80 setup page
  tools/
    build_matrix.py       six-board build → bins + per-board manifests (stdlib)
    gen_embedded.py       seed + must-resolve → embedded_list.c / must_resolve.c (stdlib)
    make_blocklist.py     hosts → blocklist.bin (ESPH)  (stdlib)
    load_test.py          concurrency / ID-crossing     (stdlib)
    seed_domains.txt
  tests/test_host.c
  Makefile
```

---

## 📝 Release Notes

The latest published release is **v1.0.0** (XIAO ESP32-C5 assets); no v1.1.0
pre-release exists yet. The notes below are kept newest-first.

### M9b (board auto-update)
- **Shared streaming installer** — `/upload` now runs through
  `blocklist_install_stream()`, preserving header-first validation, needed-only
  erase, abort invalidation, and the 4 KB staging buffer; the HTTPS pull path uses
  the same installer and records `installed_sha` in NVS after success.
- **Strict HTTPS auto-update** — `src/auto_update.cpp` fetches the published
  `standard/list-manifest.json` and `blocklist.bin` via `NetworkClientSecure` +
  the built-in ESP CA bundle with full certificate validation (no redirects, no
  `setInsecure`), compares SHA-256 with `installed_sha`, aborts downloads below
  60 KB free heap, and installs only when the manifest differs. Defaults: enabled
  weekly (168 h, first check ~30 s after boot) on PSRAM boards, disabled on
  no-PSRAM boards; `cfg/autoupd_url` defaults to
  `https://coconut-is-tasty.github.io/esp-adblock/firmware/lists`.
- **Must-resolve self-test + rollback** — after install, the embedded 33-name list
  (`lists/must_resolve.txt` → `src/must_resolve.c`) is looked up; any hit
  invalidates the candidate and restores the published `blocklist.prev.bin`
  (`rolled_back`). A SHA mismatch is invalidated and rolled back the same way
  (`verify_failed` if no prev is restorable). Manual `LIST_ROLLBACK` restores prev.
- **Serial + site** — `STATS` adds `last_check_at`, `last_result`, `installed_sha`;
  new verbs `UPDATE_CHECK`, `UPDATE_NOW`, `LIST_ROLLBACK`, `AUTOUPD_GET`,
  `AUTOUPD_SET <0|1> <interval_h>` in `docs/SERIAL_PROTOCOL.md`. Site section 07
  adds an auto-update card showing installed/available count + short SHA, last
  check/result, and Check / Update now / Rollback buttons (graceful without
  `navigator.serial`).
- **Tests** — host tests cover SHA-256 vectors, manifest parsing/compare, size/SHA
  mismatch, self-test pass/fail callbacks, rollback selection, and new serial
  verbs; Python tests verify generated embedded/must-resolve tables.

### M9a (automation)
- **Scheduled blocklist refresh** — `.github/workflows/refresh-blocklists.yml`:
  weekly validate job (fresh fetch + guards, never commits) and monthly/manual publish
  job with a >15% count-anomaly gate (opens/updates `blocklist count anomaly: <tier>`
  issue and aborts), prev-artifact rotation, `list-manifest.json`, and provenance
  updates; see [Blocklist Release Cadence](#-blocklist-release-cadence).

### M7 (multi-board)
- **Six-board matrix** — `esp32c5` (shipping/tested), `esp32c3` and `esp32c6`
  (hardware tested), `esp32`, `esp32c3o` and `esp32s3` (awaiting sign-off) via
  `tools/build_matrix.py`; per-board bins and manifests in `docs/firmware/<id>/`
  drive the site's board selector and flasher.
- **Corrected C3-OLED panel (M7c)** — 0.42 inch **72×40** SSD1306, I2C **0x3C**,
  SDA **GPIO5**, SCL **GPIO6**; 5 pages, column offset 28, mux 0x27, u8g2
  `SSD1306_72X40_ER` init, tight 5×7 font (13-char IPv4 fits), showing brand / IP /
  blocked / queries. Earlier oversized-panel assumption removed from firmware and site.
- **Site** — board selector, manifest-driven esptool-js 0.7.1 flasher, chip
  autodetect (preserves C3-OLED for ESP32-C3), `connBoard`, token row, live at
  <https://coconut-is-tasty.github.io/esp-adblock/>.

### v1.0.0 (M6)
- **Per-device upload token** — moved from a compile-time default to NVS
  (`cfg/token`); generated as a random 16-hex token on first boot and printed once
  in the boot log. `/upload` authenticates against the NVS token (the
  compile-time `ESPHOLE_UPLOAD_TOKEN` is only a last-resort fallback). New serial
  verbs `TOKEN_GET` / `TOKEN_SET` plus an Upload-token row in the web console.
- **Canary exclusion** — `tools/make_blocklist.py --exclude FILE` skips
  suffix-matched canary domains so anti-adblock nag walls don't fire. Starter list
  `tools/canaries.txt` and how-to in `docs/CANARIES.md`.
- **Release package** — `release/` contains the five flashable binaries, the
  esptool 5-offset command, a quickstart, and a zipped
  `esp-adblock-firmware-v1.0.0.zip` plus a dated `blocklist-<YYYY-MM-DD>.bin`.
- Includes all prior milestones: M1 DNS sinkhole, M2 mmap blocklist + PSRAM LRU
  cache, M3 hardening + TCP:53 relay + LAN upload, M4 runtime Wi-Fi provisioning
  (soft-AP → NVS), M5 USB-serial command console, and the in-browser flasher.

---

## 🤝 Contributing

Contributions are welcome! See **[CONTRIBUTING.md](CONTRIBUTING.md)** for the PR
process, coding style, and blocklist-generator rules.

## 📜 License

Firmware and website code are released under the **MIT License** — see
[LICENSE](LICENSE). Compiled blocklist assets (`docs/firmware/lists/`, `release/`)
are **GPL-3.0** aggregated data from upstream Hagezi / OISD sources — see
[lists/NOTICE.md](lists/NOTICE.md) and
[lists/LICENSE-GPL-3.0.txt](lists/LICENSE-GPL-3.0.txt).
