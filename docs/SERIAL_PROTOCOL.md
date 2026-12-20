# esp-adblock USB-serial protocol

A machine-readable command protocol over the **native USB-Serial/JTAG** port
(115200 baud, 8N1). It lets the web console configure Wi-Fi and read live stats
from a desktop — **no phone and no soft-AP required**.

> This is a *second door* into the same NVS credential store and connect logic
> used by the M4 soft-AP setup. Nothing here replaces the soft-AP
> (`esp-adblock-setup` → `http://192.168.4.1`), `/reset-wifi`, or the BOOT-hold
> recovery path. Serial is additive.

---

## Transport & framing

- **Port:** the board's native USB (macOS `/dev/cu.usbmodem*`, Linux
  `/dev/ttyACM0`, Windows `COMx`).
- **Baud:** `115200` (USB-CDC ignores the baud rate but terminals require one).
- **Framing:** one command per line, terminated by `\n` (a trailing `\r` is
  tolerated and stripped). Each command produces **exactly one** `OK …` or
  `ERR …` response line.
- **ASCII** only.

The console may also receive human `[...]` log lines and structured `EVENT …`
lines interleaved. The client **displays everything** but interprets only lines
beginning with `OK `, `ERR `, or `EVENT `.

---

## Quoting & escaping

- Tokens are separated by one or more spaces or tabs.
- A token may be **double-quoted**: `"My Home Net"`. Quoted tokens may contain
  spaces.
- Inside a quoted token, exactly two escapes are recognised:
  - `\"` → a literal `"` (double quote)
  - `\\` → a literal `\` (backslash)
- A backslash before **any other** character is an error (`ERR bad_args parse_-5`).
- A bare (unquoted) token may **not** contain spaces or `"` (`ab"cd"` is an error).
- An unterminated quote is an error (`ERR bad_args parse_-4`).
- SSIDs and passwords **are quoted** because they may contain spaces.

> Parser error codes (`ERR bad_args parse_<n>`): `-1` empty, `-2` too many
> tokens, `-3` token too long, `-4` unterminated quote, `-5` bad escape,
> `-6` unexpected quote.

---

## Commands

| Command | Response | Notes |
|---|---|---|
| `PING` | `OK pong` | Liveness check. |
| `STATS` | `OK queries=<n> blocked=<n> forwarded=<n> forwarded_ok=<n> cached=<n> errors=<n> tcp=<n> blocklist=<n> heap_free=<n> psram_free=<n> uptime_ms=<n> last_check_at=<n> last_result=<token> installed_sha=<64hex|none> doh_ok=<n> doh_err=<n> doh_fallback=<n> doh_conns=<n>` | Keys match the `/stats` JSON **exactly**. |
| `WIFI_GET` | `OK ssid="<ssid>" mode=static\|dhcp ip=<ip> gw=<gw> mask=<mask>` | Or `OK none` if no credentials are stored. For DHCP, `ip/gw/mask` are `0.0.0.0`. |
| `WIFI_SET "<ssid>" "<pass>"` | `OK saved` | DHCP mode. Reconnects **asynchronously** (no blocking). |
| `WIFI_SET_STATIC "<ssid>" "<pass>" <ip> <gw> <mask>` | `OK saved` | Static mode. All three must be valid dotted-quads. |
| `WIFI_CLEAR` | `OK cleared` | Erases NVS creds. **Does not reboot**, so you can immediately send a new `WIFI_SET`. |
| `REBOOT` | `OK rebooting` | Replies, then `esp_restart()`. |
| `TOKEN_GET` | `OK token="<t>"` | Returns the per-device upload token (NVS `cfg/token`). |
| `TOKEN_SET "<t>"` | `OK saved` | Sets a new upload token; validated 8–64 chars, quoted/escaped like `WIFI_SET`. |
| `UPDATE_CHECK` | `OK started` | Async. Fetches `<base>/standard/list-manifest.json` over HTTPS and compares its SHA-256 with `installed_sha`; result via `EVENT update_result` (`available` / `up_to_date`). |
| `UPDATE_NOW` | `OK started` | Async. Like `UPDATE_CHECK`, then installs the manifest artifact if newer, runs the embedded must-resolve self-test, and rolls back to `blocklist.prev.bin` on failure. |
| `LIST_ROLLBACK` | `OK started` | Async. Restores the published `blocklist.prev.bin` named by the manifest (`rollback_ok`, or `already_prev`). |
| `AUTOUPD_GET` | `OK enabled=<0\|1> interval_h=<n> busy=<0\|1>` | Current auto-update config and whether an async task is running. |
| `AUTOUPD_SET <enabled> <interval_h>` | `OK saved` | Sets `cfg/autoupd_enabled` (0/1) and `cfg/au_interval_h` (1–8760 hours). Does not interrupt an in-flight update. |
| `HOSTNAME_GET` | `OK hostname=<label>` | Current mDNS label (default `esp-adblock`, advertised as `esp-adblock.local`). |
| `HOSTNAME_SET <label>` | `OK saved hostname=<label>` | Validates 1–32 chars from `[A-Za-z0-9-]`, no dots, no leading/trailing `-`; lowercases, stores NVS `cfg/hostname`, and restarts mDNS on station + setup AP immediately. |
| `DOH_GET` | `OK enabled=<0\|1> url=<url> state=<healthy\|backoff\|idle\|disabled\|unsupported> conns=<n> ok=<n> err=<n> fallback=<n>` | Current DoH config, health state and counters. `idle` means enabled but not armed (provisioning / no Wi-Fi); `backoff` means the TLS pool is retrying after a failure. |
| `DOH_SET <enabled> [url]` | `OK saved` | Sets NVS `cfg/doh_enabled` and optionally `cfg/doh_url` (strict `https://host[:port][/path]`). 8 MB PSRAM boards only for `enabled=1`; 4 MB boards return `ERR psram_required`. Omitting `url` keeps the current endpoint. |

`UPDATE_CHECK`, `UPDATE_NOW`, and `LIST_ROLLBACK` are **asynchronous**: the
`OK started` line only acknowledges queueing. Wait for the matching
`EVENT update_result` line (and then poll `STATS` if needed). Only one
auto-update operation may be queued or running; another request gets
`ERR busy`. `autoupd_enabled` gates only the periodic scheduled task (default
on when PSRAM is present, off on no-PSRAM boards; default interval 168 h, first
check ~30 s after boot); the manual commands above still run when it is 0.

### Auto-update behavior

- All manifest/artifact URLs are strict `https://` under
  `cfg/autoupd_url` (default
  `https://coconut-is-tasty.github.io/esp-adblock/firmware/lists`); the board
  validates certificates against the built-in ESP CA bundle, never uses an
  insecure mode, and does not follow redirects. SNTP time must be valid before
  a fetch.
- Auto-update tracks the **standard** tier. `installed_sha` is the SHA-256 of
  the active ESPH image (16-byte header + `count * 8`), persisted in NVS and
  resynced from flash at boot and after `/upload`.
- Downloads require at least **60 KB** free heap before and during transfer;
  otherwise they abort with `heap_low`/`download_failed`.
- After installing a candidate, every name in the embedded must-resolve list
  is looked up (including parent-suffix blocks). Any hit invalidates the
  candidate immediately and restores the manifest's `prev_sha256` artifact
  (`rolled_back`) or leaves the invalidated table on the embedded fallback
  (`selftest_failed`/`rollback_failed`). A SHA-256 mismatch is handled the same
  way (`verify_failed` if no prev can be restored).

### DoH upstream behavior

- On 8 MB PSRAM boards (XIAO ESP32-C5, ESP32-S3), clean queries are forwarded
  to the DoH endpoint as the client's **original DNS wire bytes** in an HTTP
  `POST` with `Content-Type: application/dns-message`; the response body is
  returned verbatim, so the DNS transaction ID is preserved end to end.
- The pool keeps **four** persistent strict-TLS connections (one in-flight
  query per connection, no pipelining) with TLS session resumption. If all
  four are busy a query queues for at most **250 ms**, then is served through
  the existing plain `1.1.1.1:53` upstream (`doh_fallback` increments).
- TLS, handshake, HTTP and timeout failures close the connection, mark the
  pool unhealthy and fall back to plain DNS. Retries use exponential backoff
  from **30 s to 15 min**; the first successful probe recovers the pool. The
  blocklist/cache path is unchanged.
- Defaults: `cfg/doh_enabled` is `1` on PSRAM boards and `0` on no-PSRAM
  boards; `cfg/doh_url` defaults to
  `https://cloudflare-dns.com/dns-query`. DoH is idle during soft-AP
  provisioning and arms on station connect. Certificates are validated
  against the built-in ESP CA bundle with the endpoint hostname used for SNI;
  insecure mode is never used. **4 MB boards keep plain DNS only** and reject
  `DOH_SET 1` with `ERR psram_required` (the code is compiled, default-off).
- `STATS` / `/stats` expose `doh_ok`, `doh_err`, `doh_fallback` and
  `doh_conns`; `DOH_GET` adds the URL, connection count and the derived
  health state (`healthy`, `backoff`, `idle`, `disabled`, `unsupported`).
  `doh_err` counts failed DoH attempts, while `doh_fallback` counts
  queries served through plain DNS after DoH was intended.

### Errors

| Error line | Meaning |
|---|---|
| `ERR unknown_cmd <name>` | First token isn't a known verb. |
| `ERR bad_args <detail>` | Wrong arg count/format, bad IPv4, bad quoting, or `line_too_long`. |
| `ERR nvs_write` | Saving/clearing NVS failed. |
| `ERR busy` | An auto-update async operation is already queued or running. |
| `ERR bad_enabled` | `AUTOUPD_SET` first arg must be `0` or `1`. |
| `ERR bad_interval` | `AUTOUPD_SET` second arg must be unsigned decimal digits. |
| `ERR interval_range` | Interval must be 1–8760 hours. |
| `ERR bad_hostname` | `HOSTNAME_SET` label must be 1–32 chars `[A-Za-z0-9-]`, no dots, no leading/trailing `-`. |
| `ERR bad_url` | `DOH_SET` URL must be strict `https://host[:port][/path]` (no userinfo, whitespace, fragments or non-443 insecure schemes). |
| `ERR psram_required` | `DOH_SET 1` on a 4 MB no-PSRAM board; DoH is an 8 MB-board feature. |

IPv4 fields are validated as strict dotted-quads (`a.b.c.d`, each `0–255`,
≤3 digits, no leading sign). `256.1.1.1`, `1.2.3`, `1.2.3.4.5` are rejected.

---

## Structured EVENTS

Emitted by the existing connect/provision machinery so the console never has to
regex the human logs:

| Event | Fields |
|---|---|
| `EVENT wifi_connected ip=<x> rssi=<n>` | STA joined a network. |
| `EVENT wifi_failed` | A connection attempt failed. |
| `EVENT prov_started` | Entered soft-AP provisioning mode. |
| `EVENT prov_done` | Credentials saved; the setup AP is shutting down and the board switches to STA (no reboot). |
| `EVENT update_result result=<token> installed_sha=<64hex\|none> last_check_at=<epoch>` | An async `UPDATE_CHECK` / `UPDATE_NOW` / `LIST_ROLLBACK` or scheduled auto-update finished. |

`result` tokens (stored in NVS `cfg/last_result` and printed by `STATS`):
`up_to_date`, `available`, `updated`, `rolled_back`, `rollback_ok`,
`already_prev`, `check_failed`, `bad_manifest`, `download_failed`,
`verify_failed`, `selftest_failed`, `rollback_failed`, `heap_low`, `no_wifi`.
Before the first operation `last_result=never`. `last_check_at` is epoch
seconds of the last successful manifest fetch (`0` before the first check).
Human `[autoupd]` log lines (including `self-test failed` and `rolled back`)
are informational and may interleave with the `EVENT` line.

---

## Example sessions

All examples are literal text to send (each line ends with `\n`).

### 1) Set DHCP credentials

```
PING
→ OK pong

WIFI_SET "My Home Net" "s3cret pa55"
→ OK saved
EVENT wifi_connected ip=192.168.1.42 rssi=-58
```

### 2) Set a static IP

```
WIFI_SET_STATIC "My Home Net" "s3cret pa55" 192.168.1.53 192.168.1.1 255.255.255.0
→ OK saved
EVENT wifi_connected ip=192.168.1.53 rssi=-60
```

### 3) Read stats

```
STATS
→ OK queries=1284 blocked=712 forwarded=540 forwarded_ok=531 cached=193 errors=3 tcp=0 blocklist=222415 heap_free=148512 psram_free=7961504 uptime_ms=930011 last_check_at=1790000000 last_result=up_to_date installed_sha=<64-hex> doh_ok=498 doh_err=0 doh_fallback=2 doh_conns=4
```

### 4) Read current config, then clear + reboot (re-provision)

```
WIFI_GET
→ OK ssid="My Home Net" mode=static ip=192.168.1.53 gw=192.168.1.1 mask=255.255.255.0

WIFI_CLEAR
→ OK cleared

PING
→ OK pong            (device still up; NVS now empty)

REBOOT
→ OK rebooting       (board returns to the "esp-adblock-setup" soft-AP)
```

### 5) Escaped quotes / backslashes in an SSID

```
WIFI_SET "Bob \"Work\" Wi-Fi" "pa\\ss"
→ OK saved
```
(Decoded SSID is `Bob "Work" Wi-Fi`; decoded password is `pa\ss`.)

### 6) Upload token (per-device, `POST /upload` auth)

```
TOKEN_GET
→ OK token="3f9a2c7d1e4b6a80"

TOKEN_SET "my-new-token-1234"
→ OK saved
```
The token is generated on first boot (16 hex chars) and printed once in the boot
log; `POST /upload` must send it as `X-Blocklist-Token: <t>`.

### 7) Auto-update check, update, rollback

```
AUTOUPD_GET
→ OK enabled=1 interval_h=168 busy=0

UPDATE_CHECK
→ OK started
...
EVENT update_result result=available installed_sha=<64-hex> last_check_at=1790000123

UPDATE_NOW
→ OK started
... (DNS answers pause while flash swaps)
EVENT update_result result=updated installed_sha=<new-64-hex> last_check_at=1790000123

UPDATE_NOW
→ OK started
...
EVENT update_result result=up_to_date installed_sha=<new-64-hex> last_check_at=1790000450

LIST_ROLLBACK
→ OK started
...
EVENT update_result result=rollback_ok installed_sha=<prev-64-hex> last_check_at=1790000450
```

### 8) Configure automatic updates

```
AUTOUPD_SET 1 24
→ OK saved

AUTOUPD_SET 0 168
→ OK saved

AUTOUPD_SET 2 24
→ ERR bad_enabled

AUTOUPD_SET 1 0
→ ERR interval_range
```

### 9) DoH upstream (8 MB PSRAM boards)

```
DOH_GET
→ OK enabled=1 url=https://cloudflare-dns.com/dns-query state=healthy conns=4 ok=498 err=0 fallback=2

DOH_SET 1 https://dns.google/dns-query
→ OK saved

DOH_SET 0
→ OK saved

DOH_GET
→ OK enabled=0 url=https://dns.google/dns-query state=disabled conns=0 ok=498 err=0 fallback=2
```

On a 4 MB no-PSRAM board:

```
DOH_SET 1
→ ERR psram_required
```

`DOH_SET 1 <bad-url>` returns `ERR bad_url`; a NVS write failure returns
`ERR nvs_write`. Changing the URL closes the existing TLS connections and
reconnects lazily on the next query; disabling DoH closes the pool and returns
to plain DNS immediately.

---

## Client state-machine hints

- Send a command, then read **lines until** one starts with `OK ` or `ERR `
  (skip `[` logs and buffer `EVENT ` lines as they arrive).
- `STATS` is safe to poll every 1–2 s.
- After `WIFI_SET*`, do **not** assume the link is up — wait for
  `EVENT wifi_connected` or `EVENT wifi_failed`.
- After `REBOOT`, the port closes and the MAC/port may re-enumerate; wait ~1 s
  and reconnect.
- Cap lines at the device's `LINE_MAX` (320 bytes); longer lines get
  `ERR bad_args line_too_long`.
