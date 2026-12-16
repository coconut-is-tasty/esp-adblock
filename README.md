<div align="center">

![Header](https://capsule-render.vercel.app/api?type=waving&color=gradient&customColorList=1,2,4,5,10,11,12,14,15,20,21,24,28&height=200&section=header&text=ESP%20Adblock&fontSize=70&animation=twinkling&fontAlignY=35&desc=A%20Custom%20DNS%20Sinkhole%20for%20ESP32-C5&descAlignY=60&descAlign=50)

![Typing SVG](https://readme-typing-svg.demolab.com?font=Fira+Code&pause=1000&color=00FF00&center=true&vCenter=true&width=435&lines=Blocking+ads+at+the+DNS+level;Lightweight+and+fast;Runs+on+XIAO+ESP32-C5;No+Pi+required!)

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](#-license)
[![Platform: ESP32-C5](https://img.shields.io/badge/Platform-ESP32--C5-blue.svg)](#-hardware-requirements)
[![Framework: Arduino / ESP-IDF](https://img.shields.io/badge/Framework-Arduino%20%2F%20ESP--IDF-green.svg)](#-architecture)
[![Live site](https://img.shields.io/badge/site-coconut--is--tasty.github.io%2Fesp--adblock-brightgreen.svg)](https://coconut-is-tasty.github.io/esp-adblock/)
[![In-browser flasher](https://img.shields.io/badge/flasher-in--browser-00b0ff.svg)](https://coconut-is-tasty.github.io/esp-adblock/#install)
[![M5 serial console](https://img.shields.io/badge/M5-serial%20console-00e676.svg)](https://coconut-is-tasty.github.io/esp-adblock/#console)

**🌐 Live site & browser flasher: <https://coconut-is-tasty.github.io/esp-adblock/>** —
flash, configure and monitor the board from one browser tab.

**A from-scratch DNS sinkhole for the Seeed XIAO ESP32-C5.** No dnsmasq, no Pi-hole,
no third-party libraries, no TLS bloat. One non-blocking `select()` loop, an
mmap'd sorted FNV-1a blocklist (≈778k domains), and a TTL-aware LRU cache in PSRAM.

</div>

---

## 🚀 Features

- **DNS sinkhole** — UDP :53 answers blocked names instantly: `A → 0.0.0.0`,
  `AAAA → ::`, everything else (incl. `HTTPS`/type 65) → `NOERROR/NODATA`.
- **778k domain capacity** — sorted 64-bit FNV-1a hashes in the `blocks` partition,
  binary-searched over an `mmap` mapping with **zero heap** in the hot path.
- **PSRAM LRU cache** — 512 raw-response entries honoring the real answer TTL,
  keeping the internal SRAM budget tiny.
- **Safe forwarding** — every query gets a unique wire ID; replies are relayed
  with the client's original transaction ID restored (no cross-talk under load).
- **TCP:53 relay** — full upstream TCP with 2-byte length prefix, so truncated
  (`TC=1`) responses still work.
- **LAN upload API** — swap the blocklist over plain HTTP (`X-Blocklist-Token`),
  written to flash under a lookup mutex (`munmap → erase → write → re-mmap`).
- **Hardened** — task watchdog, Wi-Fi-loss reconnect + restart, daily reboot.
- **Firefox DoH killer** — `use-application-dns.net → NXDOMAIN` automatically.
- **Suffix matching** — blocking `doubleclick.net` also blocks
  `ads.doubleclick.net`, but a bare TLD (`com`, `net`) is **never** blocked.

---

## 🛠️ Hardware Requirements

| Item | Detail |
|---|---|
| **Board** | Seeed **XIAO ESP32-C5** (`ESP32-C5HR8`) — single-core RISC-V @ 240 MHz |
| **Memory** | 8 MB flash, 8 MB PSRAM (QUAD @ 80 MHz), 384 KB SRAM |
| **Radio** | Dual-band Wi-Fi 6 |
| **Cable** | **USB-C data cable** (charge-only cables won't enumerate the serial port) |
| **Antenna** | Bundled u.FL is **2.4 GHz only**; 5 GHz needs a dual-band u.FL antenna |

> ⚠️ The sinkhole is a **2.4 GHz** STA by default. No Ethernet MAC — wired would
> require an SPI W5500 (out of scope).

### Multi-board support (M7)

One source tree builds for **six boards** via `tools/build_matrix.py` (FQBN options
are discovered from the core, not hardcoded). **Only the XIAO ESP32-C5 is shipping
and hardware-tested**; the other five compile + pass host tests and await hardware
sign-off.

| Board id | FQBN base | Flash | PSRAM | USB | Bootloader | Cores | OLED | Status |
|---|---|---|---|---|---|---|---|---|
| `esp32c5` | `XIAO_ESP32C5` | 8 MB | 8 MB | native | `0x2000` | 1 | no | shipping · tested |
| `esp32` | `esp32` | 4 MB | none | UART bridge | `0x1000` | 2 | no | needs hardware sign-off |
| `esp32c3` | `esp32c3` | 4 MB | none | native CDC | `0x0` | 1 | no | needs hardware sign-off |
| `esp32c3o` | `esp32c3` | 4 MB | none | native CDC | `0x0` | 1 | yes (SSD1306) | needs hardware sign-off |
| `esp32c6` | `XIAO_ESP32C6` | 4 MB | none | native CDC | `0x0` | 1 | no | needs hardware sign-off |
| `esp32s3` | `esp32s3` | 8 MB | 8 MB | native CDC | `0x0` | 2 | no | needs hardware sign-off |

- **8 MB boards** (`esp32c5`, `esp32s3`) use `custom8.csv`: app 2 MB @0x10000,
  `blocks` 5.94 MB @0x210000 (87,677-domain list), 512-entry PSRAM cache.
- **4 MB boards** (`esp32`, `esp32c3`, `esp32c3o`, `esp32c6`) use `custom4.csv`:
  single-app 1.625 MB @0x10000, `blocks` 2.31 MB @0x1B0000 (~303k capacity). No
  PSRAM ⇒ the DNS cache falls back to a 96-entry SRAM LRU (size follows the
  **actual detected** PSRAM at runtime).
- **Native-USB boards** enable USB-CDC-on-boot so the serial console works; the
  classic ESP32 uses the UART bridge (DTR/RTS bootloader entry via esptool-js).
- Build all boards: `python3 tools/build_matrix.py` → `release/<board>/` and
  `docs/firmware/<board>/manifest.json`; the web flasher reads the manifest and
  auto-detects the chip after Connect.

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
        │  rewrite ID ──▶ 1.1.1.1:53        │  blocklist (mmap  │
        │       ▲              │            │   binary search)  │
        │       └── restore ───┘            └───────────────────┘
        │       original ID + relay reply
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
cp secrets.example.h secrets.h          # only the upload TOKEN is needed (Wi-Fi is set up at runtime)

CLI="/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli"
FQBN="esp32:esp32:XIAO_ESP32C5:FlashSize=8M,PartitionScheme=custom8,PSRAM=enabled"

"$CLI" compile --fqbn "$FQBN" --output-dir out esp-adblock
"$CLI" upload  --fqbn "$FQBN" --port /dev/cu.usbmodemXXXX esp-adblock
```

> First time only: copy `custom8.csv` into the core's `tools/partitions/` and
> `boards.local.txt` next to `boards.txt`, then **restart the Arduino IDE** so the
> "Custom 8MB" menu entry appears.

### 2️⃣ First-time setup (Wi-Fi provisioning — no rebuild)

The firmware ships with **no baked Wi-Fi credentials**, so the same binary works
on any network. On first boot (or after a reset) it opens a setup hotspot:

1. **Power the board** over USB. The serial log prints
   `[prov] AP SSID: esp-adblock-setup (OPEN)  http://192.168.4.1`.
2. On your **phone/laptop**, join the open Wi-Fi network **`esp-adblock-setup`**
   (it is open — safe because it's a local, internet-less AP with no LAN path).
3. Open **http://192.168.4.1** in a browser.
4. Enter your **Wi-Fi name + password** (and optionally tick *Use static IP* and
   fill IP / gateway / mask). Submit.
5. The device joins your Wi-Fi, shows **"Connected — IP: x.x.x.x"**, saves the
   settings to NVS, shuts the setup AP down, and reboots into normal service.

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
# fetch + build (one list: StevenBlack unified, cached to data/ and reused)
python3 tools/make_blocklist.py --fetch
#   If your Python lacks CA certs (common on macOS framework builds):
#   python3 tools/make_blocklist.py --fetch --insecure

# flash to the "blocks" partition @ 0x210000
esptool.py --port <X> --chip esp32c5 --before no_reset \
    write_flash 0x210000 blocklist.bin
```

`blocklist.bin` layout (little-endian): `char magic[4]="ESPH"; u32 version;
u32 count; u32 reserved;` then `count × uint64` sorted hashes from offset **16**.
On boot the firmware validates the magic and clamps
`count <= (part->size-16)/8`; on failure it falls back to the embedded seed list.
**Swap = re-flash @ 0x210000, no firmware rebuild.**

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
     -H 'X-Blocklist-Token: change-me-please' \
     http://<ip>:8080/upload
curl http://<ip>:8080/reset-wifi      # clear Wi-Fi creds + reboot to setup AP
```

`GET /stats` returns JSON: `queries, blocked, forwarded, forwarded_ok, cached,
errors, blocklist, heap_free, psram_free, psram_total, uptime_ms`.
`POST /upload` validates the image (magic, exact length, capacity, ascending
order) **before** any flash write.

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
suffix walk (bare-TLD safety), header validation, TTL scan, and upload validation.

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
| `ESPHOLE_UPLOAD_TOKEN` | Shared secret required in `X-Blocklist-Token` for `POST /upload` |
| `ESPHOLE_DEFAULT_SSID` / `_PASS` / `_STATIC` / `_IP` / `_GW` / `_MASK` | **Optional** last-resort fallback, used only when NVS is empty. Leave undefined for pure runtime provisioning. |

The firmware **boots and runs with no credentials compiled in** — it enters setup
mode instead.

Upstream resolver is `1.1.1.1:53` (override with `-DESPHOLE_UPSTREAM_IP="x.x.x.x"`).

> **Hardening:** task watchdog (30 s), Wi-Fi reconnect every 20 s → restart after
> 5 min offline, daily reboot fallback. Stats are RAM-only; the *only* flash
> writes are blocklist uploads.

> **Known limitations:** same-origin ads (YouTube / Twitch / Spotify) are served
> from the content domain and are not blockable by DNS. Admin server has no TLS —
> keep it on a trusted LAN.

---

## 📂 Source layout

```
esp-adblock/
  esp-adblock.ino            Wi-Fi STA/provisioning + boot reporting (C++)
  secrets.example.h       upload token + optional DEFAULT_* fallbacks (copy to secrets.h)
  partitions/custom8.csv  partition table
  partitions/boards.local.txt
  src/
    hash.[ch]             pure C17 FNV-1a 64 + qname normalize
    dns_parser.[ch]       pure C17 parse, forge, min-TTL scan
    blocklist_lookup.[ch] pure C17 header validate + binary search + suffix walk
    flash_upload.[ch]     pure C17 upload validation + erase plan
    embedded_list.[ch]    generated M1 seed hashes
    blocklist_store.[ch]/.cpp  device glue (mmap + mutex + safe upload swap)
    dns_server.[ch]/.cpp       device glue (lwIP select loop, pending table, PSRAM LRU)
    tcp_relay.[ch]/.cpp   device glue: TCP:53 relay (bounded, non-blocking)
    admin_http.[ch]/.cpp  device glue: :8080 /stats + /upload + /reset-wifi
    wifi_creds.[ch]/.cpp  device glue: NVS Wi-Fi credential store
    upload_token.[ch]/.cpp  device glue: per-device NVS upload token (cfg/token)
    provision.[ch]/.cpp   device glue: soft-AP + :80 setup page
  tools/
    gen_embedded.py       seed → embedded_list.c        (stdlib)
    make_blocklist.py     hosts → blocklist.bin (ESPH)  (stdlib)
    load_test.py          concurrency / ID-crossing     (stdlib)
    seed_domains.txt
  tests/test_host.c
  Makefile
```

---

## 📝 Release Notes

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

Released under the **MIT License** — see [LICENSE](LICENSE).
