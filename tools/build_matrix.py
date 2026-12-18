#!/usr/bin/env python3
"""build_matrix.py - compile ESP-Adblock for six boards with discovered FQBN options.

STDLIB ONLY.

For each board it:
  1. Discovers the real FQBN option keys/values via `arduino-cli board details --json`
     (FlashSize, PSRAM, CDCOnBoot, PartitionScheme) - never hardcoded from memory.
     Fails loudly if a required key/value is missing.
  2. Compiles with the right PartitionScheme (custom8 for 8M, custom4 for 4M),
     USB-CDC-on-boot for native-USB boards, and -DESPBOARD_ID=<id>.
  3. Asserts the partition table fits the flash and the app fits its slot.
  4. Writes docs/firmware/<boardid>/ with the flashable bins + manifest.json
     (offsets read back from that board's CSV). The shared standard blocklist is
     referenced as ../lists/standard/blocklist.bin; release/ holds the frozen
     v1.0.0 artifacts and is not touched.

Usage:  python3 tools/build_matrix.py [--board <id>] [--cli <arduino-cli>]
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
DEFAULT_CLI = "/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli"
CORE_BOARDS_TXT = os.path.expanduser(
    "~/Library/Arduino15/packages/esp32/hardware/esp32/3.3.12/boards.txt")

# Board matrix. `fqbn` = base FQBN (discovered to be the real ids in the core).
BOARDS = [
    {"id": "esp32c5", "fqbn": "esp32:esp32:XIAO_ESP32C5", "flash_mb": 8,
     "psram": "enabled", "usb_native": True, "oled": False, "csv": "custom8",
     "partitions_key": "custom8", "chip": "esp32c5", "bootloader_offset": "0x2000"},
    {"id": "esp32", "fqbn": "esp32:esp32:esp32", "flash_mb": 4,
     "psram": "disabled", "usb_native": False, "oled": False, "csv": "custom4",
     "partitions_key": "custom4", "chip": "esp32", "bootloader_offset": "0x1000"},
    {"id": "esp32c3", "fqbn": "esp32:esp32:esp32c3", "flash_mb": 4,
     "psram": None, "usb_native": True, "oled": False, "csv": "custom4",
     "partitions_key": "custom4", "chip": "esp32c3", "bootloader_offset": "0x0"},
    {"id": "esp32c3o", "fqbn": "esp32:esp32:esp32c3", "flash_mb": 4,
     "psram": None, "usb_native": True, "oled": True, "csv": "custom4",
     "partitions_key": "custom4", "chip": "esp32c3", "bootloader_offset": "0x0"},
    {"id": "esp32c6", "fqbn": "esp32:esp32:XIAO_ESP32C6", "flash_mb": 4,
     "psram": None, "usb_native": True, "oled": False, "csv": "custom4",
     "partitions_key": "custom4", "chip": "esp32c6", "bootloader_offset": "0x0"},
    {"id": "esp32s3", "fqbn": "esp32:esp32:esp32s3", "flash_mb": 8,
     "psram": "enabled", "usb_native": True, "oled": False, "csv": "custom8",
     "partitions_key": "custom8", "chip": "esp32s3", "bootloader_offset": "0x0"},
]

TYPES = {0: "app", 1: "data"}
SUBTYPES = {("app", 0): "factory", ("data", 1): "nvs", ("data", 4): "ota"}


def run(cmd, check=True):
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if check and p.returncode != 0:
        print(p.stdout)
        raise SystemExit("command failed: " + " ".join(cmd))
    return p.stdout


def discover_options(cli, fqbn):
    out = run([cli, "board", "details", "-b", fqbn, "--json"])
    d = json.loads(out)
    opts = {}
    for co in d.get("config_options", []):
        opts[co["option"]] = {v["value"]: v.get("selected", False) for v in co["values"]}
    return opts


def pick(opts, name, wanted, required=True):
    """Return `wanted` if present in the discovered option values, else fail loudly."""
    if name not in opts:
        if required:
            raise SystemExit("FAIL: option '%s' not offered by board (wanted %s)" % (name, wanted))
        return None
    if wanted not in opts[name]:
        raise SystemExit("FAIL: option %s=%s invalid; valid=%s" %
                         (name, wanted, sorted(opts[name].keys())))
    return wanted


def build_fqbn(base, opts, flash_mb, usb_native, part_key, psram):
    # base is vend_id:arch_id:board_id; options are joined with ':' (FQBN syntax)
    options = []
    # FlashSize (e.g. "8M", "4M")
    fs = pick(opts, "FlashSize", "%dM" % flash_mb)
    options.append("FlashSize=" + fs)
    # PartitionScheme
    pick(opts, "PartitionScheme", part_key)
    options.append("PartitionScheme=" + part_key)
    # USB CDC on boot for native-USB boards
    if usb_native:
        cdc = pick(opts, "CDCOnBoot", "cdc", required=False)
        if cdc:
            options.append("CDCOnBoot=cdc")
    # PSRAM is a required option whenever the matrix specifies a mode. Never
    # silently skip it when the key is missing (that hid the M8 C5/S3 PSRAM-off
    # regression). No-PSRAM boards with psram=None simply have no such menu.
    if psram is not None:
        pick(opts, "PSRAM", psram)
        options.append("PSRAM=" + psram)
    return base + ":" + ",".join(options)


def parse_csv(path):
    rows = []
    for line in open(path, encoding="utf-8"):
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        cols = [c.strip() for c in line.split(",")]
        if len(cols) < 5:
            continue
        name, typ, sub, off, size = cols[0], cols[1], cols[2], cols[3], cols[4]
        rows.append({"name": name, "type": typ, "subtype": sub,
                     "offset": int(off, 16), "size": int(size, 16)})
    return rows


def find_csv(name):
    """Find the partition csv: repo partitions/ first, else the core's tools/partitions/."""
    for p in (os.path.join(REPO, "partitions", name + ".csv"),
              os.path.expanduser("~/Library/Arduino15/packages/esp32/hardware/esp32/3.3.12/tools/partitions/" + name + ".csv")):
        if os.path.exists(p):
            return p
    raise SystemExit("FAIL: partition csv not found: " + name)


def build_one(cli, b, blocklist_path):
    print("\n=== %s (%s) ===" % (b["id"], b["fqbn"]))
    if not os.path.exists(CORE_BOARDS_TXT):
        raise SystemExit("FAIL: core boards.txt not found: " + CORE_BOARDS_TXT)
    opts = discover_options(cli, b["fqbn"])
    fqbn = build_fqbn(b["fqbn"], opts, b["flash_mb"], b["usb_native"],
                      b["partitions_key"], b["psram"])
    print("  FQBN:", fqbn)

    # Extra -D flags for the compile. Use compiler.{c,cpp}.extra_flags rather
    # than overriding build.defines: a build.defines override clobbers board
    # menu defines such as PSRAM=enabled -> -DBOARD_HAS_PSRAM on C5/S3.
    defs = "-DESPBOARD_ID=%s" % b["id"]
    if b["oled"]:
        defs += " -DESPBOARD_OLED=1"

    outdir = os.path.join(REPO, "out_matrix", b["id"])
    buildpath = os.path.join(outdir, "build")
    shutil.rmtree(outdir, ignore_errors=True)
    os.makedirs(outdir, exist_ok=True)
    cmd = [cli, "compile", "--fqbn", fqbn, "--output-dir", outdir,
           "--build-path", buildpath,
           "--build-property", "compiler.cpp.extra_flags=" + defs,
           "--build-property", "compiler.c.extra_flags=" + defs,
           REPO]
    out = run(cmd)
    m = re.search(r"Sketch uses (\d+) bytes", out)
    if not m:
        print(out[-2000:])
        raise SystemExit("FAIL: could not parse app size for " + b["id"])
    app_size = int(m.group(1))

    # Assert the compiler actually received the board-menu PSRAM define (or
    # its absence on no-PSRAM boards). This catches build-property clobbers.
    cc_path = os.path.join(buildpath, "compile_commands.json")
    if not os.path.exists(cc_path):
        raise SystemExit("FAIL: compile_commands.json missing for " + b["id"])
    cc = json.load(open(cc_path, encoding="utf-8"))
    flags = set()
    for e in cc:
        args = e.get("arguments")
        if not args and e.get("command"):
            args = e["command"].split()
        flags.update(args or [])
    want_psram = b["psram"] in ("enabled", "opi")
    has_psram = "-DBOARD_HAS_PSRAM" in flags
    if want_psram and not has_psram:
        raise SystemExit("FAIL: %s FQBN %s requested PSRAM=%s but compiler flags lack "
                         "-DBOARD_HAS_PSRAM" % (b["id"], fqbn, b["psram"]))
    if not want_psram and has_psram:
        raise SystemExit("FAIL: %s is a no-PSRAM board but compiler flags contain "
                         "-DBOARD_HAS_PSRAM" % b["id"])
    if "-DESPBOARD_ID=%s" % b["id"] not in flags:
        raise SystemExit("FAIL: %s compiler flags lack -DESPBOARD_ID" % b["id"])

    # locate outputs
    files = os.listdir(outdir)

    def pick_file(suffix):
        for f in files:
            if f.endswith(suffix):
                return os.path.join(outdir, f)
        return None

    boot = pick_file(".ino.bootloader.bin")
    parts = pick_file(".ino.partitions.bin")
    app = pick_file(".ino.bin")
    if not boot or not parts or not app:
        raise SystemExit("FAIL: missing build artifacts for %s: %s" % (b["id"], files))

    csv = parse_csv(find_csv(b["csv"]))
    flash_bytes = b["flash_mb"] * 1024 * 1024
    boot_off = int(b["bootloader_offset"], 16)

    # ---- ASSERTIONS: partition table fits flash; app fits its slot ----
    end = max(r["offset"] + r["size"] for r in csv)
    if end != flash_bytes:
        raise SystemExit("FAIL: %s partition table ends at 0x%X != flash 0x%X" %
                         (b["id"], end, flash_bytes))
    app_row = next((r for r in csv if r["type"] == "app"), None)
    if not app_row:
        raise SystemExit("FAIL: no app partition in %s csv" % b["csv"])
    app_off = app_row["offset"]
    slot = app_row["size"]
    if app_size > slot:
        raise SystemExit("FAIL: %s app %d B > slot %d B" % (b["id"], app_size, slot))
    if boot_off < 0 or boot_off + os.path.getsize(boot) > 0x8000:
        raise SystemExit("FAIL: %s bootloader offset 0x%X does not fit before 0x8000" %
                         (b["id"], boot_off))
    blocks_row = next((r for r in csv if r["name"] == "blocks"), None)
    if not blocks_row:
        raise SystemExit("FAIL: no blocks partition in %s csv" % b["csv"])
    blocklist_size = os.path.getsize(blocklist_path)
    if blocklist_size > blocks_row["size"]:
        raise SystemExit("FAIL: %s blocklist %d B > blocks capacity %d B" %
                         (b["id"], blocklist_size, blocks_row["size"]))
    has_ota = any(r["subtype"] == "ota" for r in csv)

    # ---- copy to release/<id>/ and docs/firmware/<id>/ ----
    def emit(dest_root, with_blocklist):
        d = os.path.join(dest_root, b["id"])
        os.makedirs(d, exist_ok=True)
        shutil.copyfile(boot, os.path.join(d, "bootloader.bin"))
        shutil.copyfile(parts, os.path.join(d, "partitions.bin"))
        shutil.copyfile(app, os.path.join(d, "app.bin"))
        flash_files = [
            {"offset": hex(boot_off), "file": "bootloader.bin"},
            {"offset": "0x8000", "file": "partitions.bin"},
        ]
        if has_ota:
            # boot_app0 lands at the otadata partition (0xE000 for custom8)
            ota_row = next(r for r in csv if r["subtype"] == "ota")
            shutil.copyfile(os.path.expanduser(
                "~/Library/Arduino15/packages/esp32/hardware/esp32/3.3.12/tools/partitions/boot_app0.bin"),
                os.path.join(d, "boot_app0.bin"))
            flash_files.append({"offset": hex(ota_row["offset"]), "file": "boot_app0.bin"})
        flash_files.append({"offset": hex(app_off), "file": "app.bin"})
        if with_blocklist:
            old_block = os.path.join(d, "blocklist.bin")
            if os.path.exists(old_block):
                os.remove(old_block)
            flash_files.append({
                "address": hex(blocks_row["offset"]),
                "file": "../lists/standard/blocklist.bin",
            })
        manifest = {
            "board": b["id"], "chip": b["chip"], "fqbn": fqbn,
            "flash_mb": b["flash_mb"], "psram": b["psram"],
            "usb_native": b["usb_native"], "oled": b["oled"],
            "bootloader_offset": hex(boot_off),
            "flash_files": flash_files,
            "partitions": [{"name": r["name"], "offset": hex(r["offset"]), "size": hex(r["size"])}
                           for r in csv],
            "app_bytes": app_size,
        }
        with open(os.path.join(d, "manifest.json"), "w", encoding="utf-8") as f:
            json.dump(manifest, f, indent=2)
        return manifest

    manifest = emit(os.path.join(REPO, "docs", "firmware"), True)
    print("  app=%d B  slot=%d B  (%.1f%% of slot)  csv=%s (%s)" %
          (app_size, slot, 100.0 * app_size / slot, b["csv"],
           "OTA" if has_ota else "single-app"))
    print("  blocks=%d B / %d B (%.1f%% used)" %
          (blocklist_size, blocks_row["size"],
           100.0 * blocklist_size / blocks_row["size"]))
    print("  offsets: boot=0x%X parts=0x8000 app=0x%X blocks=0x%X" %
          (boot_off, app_off, blocks_row["offset"]))
    return {"id": b["id"], "app": app_size, "slot": slot, "csv": b["csv"],
            "offsets": {f["file"]: f.get("offset", f.get("address"))
                        for f in manifest["flash_files"]}}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cli", default=DEFAULT_CLI)
    ap.add_argument("--board", default=None, help="build only this board id")
    ap.add_argument("--blocklist", default=os.path.join(
        REPO, "docs", "firmware", "lists", "standard", "blocklist.bin"))
    args = ap.parse_args()

    if not os.path.exists(args.blocklist):
        raise SystemExit("FAIL: blocklist not found: " + args.blocklist +
                         " (run tools/make_blocklist.py first)")

    rows = []
    for b in BOARDS:
        if args.board and b["id"] != args.board:
            continue
        rows.append(build_one(args.cli, b, args.blocklist))

    print("\n=== SUMMARY ===")
    print("%-10s %10s %12s %8s %s" % ("board", "app(B)", "slot(B)", "csv", "offsets"))
    for r in rows:
        print("%-10s %10d %12d %8s %s" % (r["id"], r["app"], r["slot"], r["csv"], r["offsets"]))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
