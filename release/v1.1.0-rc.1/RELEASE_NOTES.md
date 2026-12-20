# ESP-Adblock v1.1.0-rc.1

**First multi-board release candidate.** One source tree, six ESP32 targets, with the
XIAO ESP32-C5 as the shipping reference board.

## Highlights

- **M7 · six-board support** - per-board partition tables, bootloader offsets,
  PSRAM/SRAM cache sizing and OLED support; manifest-driven in-browser flasher with
  chip autodetect.
- **M8 · tiered blocklists + streaming upload** - the standard tier fits every board,
  the max tier is 8 MB-only; `/upload` validates the header first and streams in 4 KB
  chunks under a lookup mutex with per-board capacity limits.
- **M9 · refresh + auto-update** - monthly CI publish (1st, 05:00 UTC) with a
  count-anomaly gate plus weekly validation; boards pull over strict HTTPS, run a
  must-resolve self-test and roll back to `blocklist.prev.bin` automatically.
- **M10 · mDNS + DoH** - `esp-adblock.local` on the LAN and the setup AP; DoH upstream
  on PSRAM boards with automatic plain-DNS fallback.
- **Fixes** - provisioning-mode console (no reboot loop), per-board boot banner,
  native-USB RTS reset-loop guard, Web Serial user-activation flash fix.

## Board matrix

| Board | Status |
|---|---|
| XIAO ESP32-C5 | shipping & hardware tested |
| ESP32-C3 SuperMini | hardware tested |
| XIAO ESP32-C6 | hardware tested |
| ESP32 Dev Module | compile/host-verified - awaiting hardware sign-off (flash at your own risk) |
| ESP32-C3 SuperMini OLED | compile/host-verified - awaiting hardware sign-off (flash at your own risk) |
| ESP32-S3 Dev Module | compile/host-verified - awaiting hardware sign-off (flash at your own risk) |

## Assets

- `esp-adblock-v1.1.0-rc.1-<board>.zip` for all six boards - flat bundle with the
  bootloader, partition table, `boot_app0.bin` (OTA boards), `app.bin`, the shared
  standard blocklist and a manifest-derived `FLASH_INSTRUCTIONS.txt`.
- `blocklist-standard.bin` - 222,631 domains (1,781,064 B); fits all boards.
- `blocklist-max.bin` - 354,473 domains (2,835,800 B); 8 MB boards only.

Flash from the browser at <https://coconut-is-tasty.github.io/esp-adblock/#flash> or
follow the instructions inside each zip.

**v1.0.0 remains the stable release.** This is a pre-release candidate for multi-board
testing; report issues at <https://github.com/coconut-is-tasty/esp-adblock/issues>.
