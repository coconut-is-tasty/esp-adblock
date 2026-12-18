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
| `STATS` | `OK queries=<n> blocked=<n> forwarded=<n> forwarded_ok=<n> cached=<n> errors=<n> tcp=<n> blocklist=<n> heap_free=<n> psram_free=<n> uptime_ms=<n>` | Keys match the `/stats` JSON **exactly**. |
| `WIFI_GET` | `OK ssid="<ssid>" mode=static|dhcp ip=<ip> gw=<gw> mask=<mask>` | Or `OK none` if no credentials are stored. For DHCP, `ip/gw/mask` are `0.0.0.0`. |
| `WIFI_SET "<ssid>" "<pass>"` | `OK saved` | DHCP mode. Reconnects **asynchronously** (no blocking). |
| `WIFI_SET_STATIC "<ssid>" "<pass>" <ip> <gw> <mask>` | `OK saved` | Static mode. All three must be valid dotted-quads. |
| `WIFI_CLEAR` | `OK cleared` | Erases NVS creds. **Does not reboot**, so you can immediately send a new `WIFI_SET`. |
| `REBOOT` | `OK rebooting` | Replies, then `esp_restart()`. |
| `TOKEN_GET` | `OK token="<t>"` | Returns the per-device upload token (NVS `cfg/token`). |
| `TOKEN_SET "<t>"` | `OK saved` | Sets a new upload token; validated 8–64 chars, quoted/escaped like `WIFI_SET`. |

### Errors

| Error line | Meaning |
|---|---|
| `ERR unknown_cmd <name>` | First token isn't a known verb. |
| `ERR bad_args <detail>` | Wrong arg count/format, bad IPv4, bad quoting, or `line_too_long`. |
| `ERR nvs_write` | Saving/clearing NVS failed. |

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
| `EVENT prov_done ip=<x>` | Provisioning finished; rebooting to STA. |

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
→ OK queries=1284 blocked=712 forwarded=540 forwarded_ok=531 cached=193 errors=3 tcp=0 blocklist=222415 heap_free=148512 psram_free=7961504 uptime_ms=930011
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
