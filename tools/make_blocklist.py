#!/usr/bin/env python3
"""make_blocklist.py - Build ESPH blocklist.bin from hosts/domains sources. STDLIB ONLY.

Two modes:

1) Legacy single-file mode (unchanged ESPH byte format):
       python3 tools/make_blocklist.py [--input FILE | --fetch] [--out blocklist.bin]
                                       [--refresh] [--exclude LISTFILE]

2) Tiered mode (M8):
       python3 tools/make_blocklist.py --tier standard \
           --sources lists/sources.standard.txt \
           [--prefer-cache|--offline] [--out data/blocklist-standard.bin]

   Sources are parsed in priority order, normalized, deduplicated, pruned of
   redundant subdomains (firmware lookup is suffix-matched), allowlisted
   (suffix-matched), capped by dropping lowest-priority sources wholesale, and
   checked against lists/must_resolve.txt before writing the binary.

Output (little-endian, byte-format identical to M2/M6/M7):
    offset 0 : char magic[4]   = "ESPH"
    offset 4 : uint32 version  = 1
    offset 8 : uint32 count
    offset 12: uint32 reserved = 0
    offset 16: uint64 hashes[count]   sorted ascending, FNV-1a 64 of normalized name
"""
import argparse
import datetime
import hashlib
import ipaddress
import json
import os
import re
import shutil
import ssl
import struct
import sys
import urllib.error
import urllib.request

FNV_OFFSET = 0xCBF29CE484222325
FNV_PRIME = 0x100000001B3
MASK64 = (1 << 64) - 1

HEADER_MAGIC = b"ESPH"
HEADER_VERSION = 1
HEADER_SIZE = 16
# Legacy default: 8 MB "blocks" partition (6,225,920 bytes) -> 778,238 hashes.
PARTITION_BYTES = 0x5F0000
CAPACITY = (PARTITION_BYTES - HEADER_SIZE) // 8

DEFAULT_URL = "https://raw.githubusercontent.com/StevenBlack/hosts/master/hosts"
_REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LISTS_DIR = os.path.join(_REPO_ROOT, "lists")
CACHE_DIR = os.path.join(LISTS_DIR, "cache")
CACHE_PATH = os.path.join(_REPO_ROOT, "data", "stevenblack_hosts.txt")

LABEL_RE = re.compile(r"^[a-z0-9-]+$")
LOCAL_ONLY_NAMES = {
    "localhost",
    "local",
    "broadcasthost",
    "localhost.localdomain",
    "ip6-localhost",
    "ip6-loopback",
}

MIN_DECLARED_RATIO = 0.95
COUNT_ANOMALY_THRESHOLD = 0.15
MIGRATED_URL_PATTERNS = (
    re.compile(r"/wildcard/[^/]+-onlydomains\.txt$"),
    re.compile(r"/domainswild2_[^/]+\.txt$"),
)

# Verified license metadata. Copyleft (GPL/AGPL) sources are flagged loudly in
# reports and in lists/manifest.json and require human approval before shipping
# a public release asset containing their domains.
# NOTE: Peter Lowe's list was removed 2026-12-18 (non-commercial McRae license);
# it is intentionally absent so any accidental re-enable is flagged unverified.
LICENSE_INFO = {
    "stevenblack.txt": {
        "license": "MIT",
        "license_url": "https://github.com/StevenBlack/hosts/blob/master/license.txt",
        "copyleft": False,
    },
    "urlhaus.txt": {
        "license": "abuse.ch Terms of Use (fair use; Auth-Key required)",
        "license_url": "https://abuse.ch/terms-of-use/",
        "copyleft": False,
    },
    "hagezi_multi.txt": {
        "license": "GPL-3.0",
        "license_url": "https://github.com/hagezi/dns-blocklists/blob/main/LICENSE",
        "copyleft": True,
    },
    "hagezi_pro.txt": {
        "license": "GPL-3.0",
        "license_url": "https://github.com/hagezi/dns-blocklists/blob/main/LICENSE",
        "copyleft": True,
    },
    "oisd_small.txt": {
        "license": "GPL-3.0",
        "license_url": "https://github.com/sjhgvr/oisd/blob/main/LICENSE",
        "copyleft": True,
    },
    "oisd_big.txt": {
        "license": "GPL-3.0",
        "license_url": "https://github.com/sjhgvr/oisd/blob/main/LICENSE",
        "copyleft": True,
    },
}


class BlocklistError(Exception):
    pass


def fnv1a64(data: bytes) -> int:
    h = FNV_OFFSET
    for b in data:
        h ^= b
        h = (h * FNV_PRIME) & MASK64
    return h


def normalize(name: str) -> str:
    """Lowercase + strip one trailing dot (legacy helper)."""
    name = name.strip().lower()
    if name.endswith("."):
        name = name[:-1]
    return name


def validate_domain(name: str):
    """Return normalized valid domain, or None if rejected."""
    if not name:
        return None
    name = normalize(name)
    if not name or len(name) > 253:
        return None
    if name in LOCAL_ONLY_NAMES or name == "localhost":
        return None
    # Drop IPv4/IPv6 literals.
    try:
        ipaddress.ip_address(name)
        return None
    except ValueError:
        pass
    if "." not in name:
        return None
    labels = name.split(".")
    for lab in labels:
        if not lab or len(lab) > 63:
            return None
        if not LABEL_RE.match(lab):
            return None
    return name


def parse_record(line: str, fmt: str):
    """Parse one source line. Returns normalized domain or None (rejected/skipped)."""
    s = line.rstrip("\r\n").strip()
    if not s or s.startswith("#") or s.startswith("!"):
        return None
    if fmt == "hosts":
        parts = s.split()
        if len(parts) != 2 or parts[0] not in ("0.0.0.0", "127.0.0.1"):
            return None
        return validate_domain(parts[1])
    if fmt == "domains":
        # Bare one-per-line: reject any embedded whitespace, wildcard, scheme,
        # URL path, etc. (validation also restricts to [a-z0-9.-]).
        if len(s.split()) != 1:
            return None
        return validate_domain(s)
    raise ValueError("unknown source format: %s" % fmt)


def parse_domain(line: str):
    """Legacy single-file parser: hosts line or bare domain."""
    s = line.rstrip("\r\n").strip()
    if not s or s.startswith("#") or s.startswith("!"):
        return None
    parts = s.split()
    if len(parts) == 2 and parts[0] in ("0.0.0.0", "127.0.0.1"):
        return validate_domain(parts[1])
    if len(parts) == 1:
        return validate_domain(parts[0])
    return None


def load_exclude(path: str):
    """Load an exclusion/allowlist file: one domain per line; comments allowed."""
    out = set()
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            d = validate_domain(line.split()[0])
            if d:
                out.add(d)
    return out


def is_excluded(name: str, excl: set) -> bool:
    """Suffix-match: exclude if name equals an entry or is a subdomain of one."""
    if not excl:
        return False
    labels = name.split(".")
    # Walk suffixes with at least two labels so bare TLDs never match.
    for i in range(len(labels) - 1):
        if ".".join(labels[i:]) in excl:
            return True
    return False


def prune_redundant(domains: set) -> set:
    """Drop any entry whose parent suffix is also in the set (no invented parents)."""
    out = set()
    for d in domains:
        labels = d.split(".")
        redundant = False
        # Check every proper parent suffix (keeping at least two labels).
        for i in range(1, len(labels) - 1):
            if ".".join(labels[i:]) in domains:
                redundant = True
                break
        if not redundant:
            out.add(d)
    return out


def fetch(url: str, refresh: bool, insecure: bool = False) -> str:
    """Legacy StevenBlack download into data/stevenblack_hosts.txt."""
    os.makedirs(os.path.dirname(CACHE_PATH), exist_ok=True)
    if os.path.exists(CACHE_PATH) and not refresh:
        print("[fetch] using cached", CACHE_PATH)
        return CACHE_PATH
    print("[fetch] downloading", url, "(one-time; will cache)")
    data = _http_get(url, insecure)
    with open(CACHE_PATH, "wb") as f:
        f.write(data)
    print("[fetch] cached %d bytes" % len(data))
    return CACHE_PATH


def _http_get(url: str, insecure: bool = False) -> bytes:
    req = urllib.request.Request(url, headers={"User-Agent": "esp-adblock/2.0"})
    try:
        with urllib.request.urlopen(req, timeout=60) as r:
            return r.read()
    except urllib.error.URLError as e:
        msg = str(e)
        if "CERTIFICATE_VERIFY_FAILED" in msg:
            if not insecure:
                raise BlocklistError(
                    "TLS cert verify failed fetching %s (re-run with --insecure "
                    "or populate lists/cache/)" % url)
            print("[fetch] WARNING: --insecure, skipping TLS verification")
            ctx = ssl._create_unverified_context()
            with urllib.request.urlopen(req, timeout=60, context=ctx) as r:
                return r.read()
        raise BlocklistError("fetch failed for %s: %s" % (url, e))


def load_sources_file(path: str):
    rows = []
    with open(path, "r", encoding="utf-8") as f:
        for lineno, raw in enumerate(f, 1):
            line = raw.split("#", 1)[0].strip()
            if not line:
                continue
            cols = line.split()
            if len(cols) != 3:
                raise BlocklistError("%s:%d: expected '<type> <url> <cache_file>'" %
                                     (path, lineno))
            fmt, url, cache_file = cols
            if fmt not in ("hosts", "domains"):
                raise BlocklistError("%s:%d: unsupported source type %r" %
                                     (path, lineno, fmt))
            if os.path.basename(cache_file) != cache_file or not cache_file:
                raise BlocklistError("%s:%d: cache filename must be a basename" %
                                     (path, lineno))
            rows.append({
                "format": fmt,
                "url": url,
                "cache_file": cache_file,
                "name": os.path.splitext(cache_file)[0],
            })
    if not rows:
        raise BlocklistError("no sources in " + path)
    return rows


def ensure_cache(src: dict, cache_dir: str, offline: bool, refresh: bool,
                 insecure: bool):
    """Use existing cache (offline-first); otherwise fetch URL into cache."""
    cache_path = os.path.join(cache_dir, src["cache_file"])
    if os.path.exists(cache_path) and os.path.getsize(cache_path) > 0 and not refresh:
        return cache_path, "cache"
    if offline:
        raise BlocklistError("offline mode and cache missing: " + cache_path)
    print("[fetch] downloading %s -> %s" % (src["url"], cache_path))
    data = _http_get(src["url"], insecure)
    if not data:
        raise BlocklistError("empty download for " + src["url"])
    os.makedirs(cache_dir, exist_ok=True)
    tmp = cache_path + ".part"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, cache_path)
    print("[fetch] cached %d bytes" % len(data))
    return cache_path, "fetched"


def parse_header_metadata(path: str):
    version = None
    declared = None
    header_license = None
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for i, line in enumerate(f):
            if i > 120:
                break
            s = line.strip()
            if not (s.startswith("#") or s.startswith("!") or s.startswith(";")):
                continue
            body = s.lstrip("#!;").strip()
            m = re.match(r"^(Version|last updated|Date)\s*:\s*(.+)$", body, re.I)
            if m:
                key = m.group(1).lower()
                if key == "version" and version is None:
                    version = m.group(2).strip()
                elif key in ("last updated", "date") and version is None:
                    # lower priority than an explicit Version line
                    if version is None:
                        version = m.group(2).strip()
            m = re.match(
                r"^(?:number of (?:unique )?(?:entries|domains)|entries)\s*:\s*([\d,]+)$",
                body, re.I)
            if m and declared is None:
                declared = int(m.group(1).replace(",", ""))
            m = re.match(r"^License\s*:\s*(\S+)$", body, re.I)
            if m and header_license is None:
                header_license = m.group(1).strip()
    return version, declared, header_license


def is_migrated_url(url: str) -> bool:
    path = url.split("?", 1)[0]
    return any(p.search(path) for p in MIGRATED_URL_PATTERNS)


def first_non_comment_lines(path: str, limit: int = 20):
    out = []
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            s = line.rstrip("\r\n").strip()
            if not s or s.startswith("#") or s.startswith("!"):
                continue
            out.append(s)
            if len(out) >= limit:
                break
    return out


def load_source_domains(path: str, fmt: str, source_label: str = None):
    label = source_label or path
    names = set()
    rejected = 0

    def fail_wildcard(lineno: int, text: str):
        raise BlocklistError(
            "format drift in %s:%d: normalized line starts with %r (expected "
            "bare domain, got %r)" %
            (label, lineno,
             text[:2], text[:80]))

    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for lineno, line in enumerate(f, 1):
            s = line.rstrip("\r\n").strip()
            if not s or s.startswith("#") or s.startswith("!"):
                continue
            # Guard against wildcard-format drift (e.g. upstream switching a
            # migrated bare-domain endpoint to "*.example.com" or "+.example.com").
            if s.startswith("*.") or s.startswith("+."):
                fail_wildcard(lineno, s)
            if fmt == "hosts":
                parts = s.split()
                if len(parts) >= 2 and (
                        parts[1].startswith("*.") or
                        parts[1].startswith("+.")):
                    fail_wildcard(lineno, parts[1])
            d = parse_record(line, fmt)
            if d:
                names.add(d)
            else:
                rejected += 1
    return names, rejected


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def iso_mtime(path: str) -> str:
    ts = os.path.getmtime(path)
    return datetime.datetime.fromtimestamp(
        ts, datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def count_deviation_fraction(prev_count, new_count):
    """Absolute fractional change from prev_count, or None without a baseline."""
    if prev_count is None:
        return None
    if prev_count <= 0:
        return 0.0 if new_count == 0 else float("inf")
    return abs(new_count - prev_count) / float(prev_count)


def is_count_anomaly(prev_count, new_count,
                     threshold=COUNT_ANOMALY_THRESHOLD):
    """True when the new count moves more than `threshold` from the published one.

    Exactly 15% is allowed; only a strictly greater deviation is an anomaly.
    A missing/None baseline (first publish) is never an anomaly.
    """
    deviation = count_deviation_fraction(prev_count, new_count)
    if deviation is None:
        return False
    return deviation > threshold


def load_prev_counts(path: str):
    """Load the CI previous-count hook: {"standard": N, "max": N} (null allowed)."""
    try:
        with open(path, "r", encoding="utf-8") as f:
            data = json.load(f)
    except OSError as e:
        raise BlocklistError("cannot read --prev-count %s: %s" % (path, e))
    except ValueError as e:
        raise BlocklistError("invalid JSON in --prev-count %s: %s" % (path, e))
    if not isinstance(data, dict):
        raise BlocklistError("--prev-count must be a JSON object keyed by tier")
    out = {}
    for tier, value in data.items():
        if tier not in ("standard", "max"):
            continue
        if value is None:
            out[tier] = None
        elif isinstance(value, bool) or not isinstance(value, int) or value < 0:
            raise BlocklistError(
                "--prev-count[%r] must be a non-negative integer or null" % tier)
        else:
            out[tier] = value
    return out


def source_contributions(records):
    """Per-source contribution rows used by anomaly reports/issue bodies."""
    return [{
        "name": r.get("name") or r.get("cache_file"),
        "cache_file": r.get("cache_file"),
        "contributed": r.get("contributed_unique", 0),
        "declared": r.get("declared_entries"),
        "status": r.get("status", "used"),
    } for r in records]


def format_count_anomaly(tier, prev_count, new_count, records,
                         threshold=COUNT_ANOMALY_THRESHOLD):
    deviation = count_deviation_fraction(prev_count, new_count)
    pct = "inf" if deviation == float("inf") else "%.1f%%" % (deviation * 100.0)
    contribs = ", ".join(
        "%s=%d" % (c["name"], c["contributed"])
        for c in source_contributions(records))
    return (
        "blocklist count anomaly: %s prev=%d new=%d deviation=%s "
        "(threshold >%.0f%%); per-source contributions: %s" %
        (tier, prev_count, new_count, pct, threshold * 100.0,
         contribs or "-"))


def list_manifest_sources(records):
    """Pure mapping for docs/firmware/lists/<tier>/list-manifest.json sources."""
    return [{
        "name": r["name"],
        "version": r.get("version_string_from_header"),
        "sha256": r["sha256"],
        "contributed": r.get("contributed_unique", 0),
    } for r in records]


def build_list_manifest(tier, count, bin_bytes, sha256, published_at,
                        prev_sha256, sources):
    """Pure list-manifest schema shared by publishing and host tests."""
    return {
        "tier": tier,
        "count": count,
        "bytes": bin_bytes,
        "sha256": sha256,
        "published_at": published_at,
        "prev_sha256": prev_sha256,
        "sources": list(sources),
    }


def plan_publish_rotation(publish_dir, current_exists, current_sha256):
    """Pure rotation plan for the currently published tier artifact."""
    return {
        "bin_path": os.path.join(publish_dir, "blocklist.bin"),
        "prev_path": os.path.join(publish_dir, "blocklist.prev.bin"),
        "manifest_path": os.path.join(publish_dir, "list-manifest.json"),
        "rotate_prev": bool(current_exists),
        "prev_sha256": current_sha256 if current_exists else None,
    }


def publish_tier_artifacts(publish_dir, tier, new_bin_path, final_count,
                           bin_bytes, bin_sha, records, published_at=None):
    """Rotate the old tier bin to .prev and install the new bin + list manifest."""
    os.makedirs(publish_dir, exist_ok=True)
    bin_path = os.path.join(publish_dir, "blocklist.bin")
    if os.path.abspath(new_bin_path) == os.path.abspath(bin_path):
        raise BlocklistError(
            "--out must not point at --publish-dir/blocklist.bin")
    current_exists = os.path.exists(bin_path)
    current_sha = sha256_file(bin_path) if current_exists else None
    plan = plan_publish_rotation(publish_dir, current_exists, current_sha)

    tmp_bin = bin_path + ".new.tmp"
    shutil.copyfile(new_bin_path, tmp_bin)
    if sha256_file(tmp_bin) != bin_sha:
        raise BlocklistError("published bin hash mismatch while staging")
    if plan["rotate_prev"]:
        tmp_prev = plan["prev_path"] + ".tmp"
        shutil.copyfile(bin_path, tmp_prev)
        os.replace(tmp_prev, plan["prev_path"])
    os.replace(tmp_bin, bin_path)

    if published_at is None:
        published_at = datetime.datetime.now(
            datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    manifest = build_list_manifest(
        tier, final_count, bin_bytes, bin_sha, published_at,
        plan["prev_sha256"], list_manifest_sources(records))
    tmp_manifest = plan["manifest_path"] + ".tmp"
    with open(tmp_manifest, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2, sort_keys=False)
        f.write("\n")
    os.replace(tmp_manifest, plan["manifest_path"])
    print("[publish] %s/blocklist.bin sha256=%s prev_sha256=%s" %
          (publish_dir, bin_sha,
           plan["prev_sha256"] if plan["prev_sha256"] else "-"))
    return manifest


def load_tiers(path: str):
    with open(path, "r", encoding="utf-8") as f:
        cfg = json.load(f)
    for tier in ("standard", "max"):
        if tier not in cfg:
            raise BlocklistError("tiers config missing %r" % tier)
        c = cfg[tier]
        for k in ("target", "hard_cap", "region_bytes"):
            if not isinstance(c.get(k), int):
                raise BlocklistError("tiers.%s.%s must be an integer" % (tier, k))
        derived = (c["region_bytes"] - HEADER_SIZE) // 8
        if c["hard_cap"] != derived:
            raise BlocklistError("tiers.%s hard_cap %d != (%d-16)//8 = %d" %
                                 (tier, c["hard_cap"], c["region_bytes"], derived))
    return cfg


def load_must_resolve(path: str):
    out = []
    if not os.path.exists(path):
        raise BlocklistError("must-resolve list missing: " + path)
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            d = validate_domain(line.split()[0])
            if not d:
                raise BlocklistError("invalid must-resolve domain: %r" % line)
            out.append(d)
    return out


def compute_tier(tier: str, cfg: dict, records, allow: set, must_resolve):
    """Run dedup/prune/allow/cap/must-resolve pipeline over loaded sources.

    records: list of dicts with name, domains, plus provenance fields, in
    priority order (highest trust first). Returns dict with final set/stats;
    raises BlocklistError on must-resolve hits or unmeetable caps.
    """
    active = list(records)
    dropped = []
    warnings = []

    def snapshot(active_rows):
        raw = sum(len(r["domains"]) for r in active_rows)
        union = set()
        for r in active_rows:
            union |= r["domains"]
        pruned = prune_redundant(union)
        kept = {d for d in pruned if not is_excluded(d, allow)}
        return {
            "raw": raw,
            "deduped": len(union),
            "pruned": len(pruned),
            "excluded": len(pruned) - len(kept),
            "final": kept,
        }

    while True:
        snap = snapshot(active)
        n = len(snap["final"])
        if n > cfg["hard_cap"]:
            if len(active) <= 1:
                raise BlocklistError(
                    "tier %s: %d domains exceeds hard_cap %d even after dropping "
                    "all lower-priority sources (only %s remains)" %
                    (tier, n, cfg["hard_cap"], active[0]["cache_file"] if active else "none"))
            victim = active.pop()
            dropped.append(victim)
            print("[cap] tier %s: %d > hard_cap %d; dropped lowest-priority source %s" %
                  (tier, n, cfg["hard_cap"], victim["cache_file"]))
            continue
        break

    if n > cfg["target"]:
        warnings.append("tier %s final count %d exceeds target %d (hard_cap %d)" %
                        (tier, n, cfg["target"], cfg["hard_cap"]))
        print("[warn] " + warnings[-1])

    # Must-resolve assertion runs BEFORE writing the .bin.
    hits = []
    for req in must_resolve:
        labels = req.split(".")
        for i in range(len(labels)):
            cand = ".".join(labels[i:])
            if cand in snap["final"]:
                offenders = [r["cache_file"] for r in active if cand in r["domains"]]
                if not offenders:
                    offenders = ["pruned/allowlisted input"]
                hits.append((req, cand, offenders))
    if hits:
        lines = []
        for req, cand, offenders in hits:
            lines.append("must-resolve %s is blocked by %s (source: %s)" %
                         (req, cand, ", ".join(offenders)))
        raise BlocklistError("; ".join(lines))

    # Attribute each final domain to the highest-priority source containing it.
    claimed = set()
    for r in active:
        mine = r["domains"] & snap["final"]
        r["contributed_unique"] = len(mine - claimed)
        r["status"] = "used"
        claimed |= mine
    for r in dropped:
        r["contributed_unique"] = 0
        r["status"] = "dropped-cap"
    if len(claimed) != len(snap["final"]):
        raise BlocklistError("internal: source attribution mismatch")

    return {
        "final_domains": snap["final"],
        "raw": snap["raw"],
        "deduped": snap["deduped"],
        "pruned": snap["pruned"],
        "excluded": snap["excluded"],
        "final_count": n,
        "active": active,
        "dropped": dropped,
        "warnings": warnings,
    }


def make_esph_bytes_from_hashes(hashes):
    buf = bytearray()
    buf += HEADER_MAGIC
    buf += struct.pack("<I", HEADER_VERSION)
    buf += struct.pack("<I", len(hashes))
    buf += struct.pack("<I", 0)
    for h in hashes:
        buf += struct.pack("<Q", h)
    return bytes(buf)


def write_tier_bin(path: str, domains: set):
    hashes = sorted(fnv1a64(d.encode("ascii")) for d in domains)
    if len(set(hashes)) != len(hashes):
        raise BlocklistError("FNV-1a 64 hash collision in %d domains" % len(hashes))
    if len(hashes) != len(domains):
        raise BlocklistError("internal: hash/domain count mismatch")
    data = make_esph_bytes_from_hashes(hashes)
    expected = HEADER_SIZE + len(domains) * 8
    if len(data) != expected:
        raise BlocklistError("internal: ESPH size %d != expected %d" %
                             (len(data), expected))
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    tmp = path + ".part"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, path)
    return len(data), hashlib.sha256(data).hexdigest()


def license_for(cache_file: str, header_license):
    info = LICENSE_INFO.get(cache_file)
    if info:
        return info["license"], info["license_url"], info["copyleft"]
    # Unknown source: do not assume permissive.
    return ("UNVERIFIED (no license metadata for %s)" % cache_file,
            header_license or "", None)


def build_tier(args):
    tiers_path = args.tiers_file or os.path.join(LISTS_DIR, "tiers.json")
    cfg_all = load_tiers(tiers_path)
    if args.tier not in cfg_all:
        raise BlocklistError("unknown tier %r" % args.tier)
    cfg = cfg_all[args.tier]

    prev_count_path = getattr(args, "prev_count", None)
    prev_counts = load_prev_counts(prev_count_path) if prev_count_path else None
    publish_dir = getattr(args, "publish_dir", None)

    sources_path = args.sources or os.path.join(
        LISTS_DIR, "sources.%s.txt" % args.tier)
    sources = load_sources_file(sources_path)
    allow_path = args.allowlist or os.path.join(LISTS_DIR, "allowlist.txt")
    must_path = args.must_resolve or os.path.join(LISTS_DIR, "must_resolve.txt")
    manifest_path = args.manifest or os.path.join(LISTS_DIR, "manifest.json")
    if args.out:
        out_path = args.out
    else:
        out_path = os.path.join(_REPO_ROOT, "data",
                                "blocklist-%s.bin" % args.tier)
    if publish_dir and os.path.abspath(out_path) == os.path.abspath(
            os.path.join(publish_dir, "blocklist.bin")):
        raise BlocklistError(
            "--out must not point at --publish-dir/blocklist.bin")

    allow = load_exclude(allow_path)
    must = load_must_resolve(must_path)

    cache_dir = args.cache_dir or CACHE_DIR
    records = []
    for src in sources:
        cache_path, mode = ensure_cache(
            src, cache_dir, args.offline, args.refresh, args.insecure)
        domains, rejected = load_source_domains(
            cache_path, src["format"], src["cache_file"])
        ver, declared, header_license = parse_header_metadata(cache_path)
        if declared is not None and len(domains) < MIN_DECLARED_RATIO * declared:
            raise BlocklistError(
                "format drift in %s: parsed %d domains < %.0f%% of declared "
                "header count %d (minimum %.1f); upstream format may have "
                "changed" %
                (src["cache_file"], len(domains),
                 MIN_DECLARED_RATIO * 100, declared,
                 MIN_DECLARED_RATIO * declared))
        lic, lic_url, copyleft = license_for(src["cache_file"], header_license)
        migrated = is_migrated_url(src["url"])
        sample = first_non_comment_lines(cache_path, 20) if migrated else []
        rec = dict(src)
        rec.update({
            "domains": domains,
            "rejected": rejected,
            "sha256": sha256_file(cache_path),
            "bytes": os.path.getsize(cache_path),
            "fetched_at": iso_mtime(cache_path),
            "version_string_from_header": ver,
            "declared_entries": declared,
            "license": lic,
            "license_url": lic_url,
            "copyleft": copyleft,
            "contributed_unique": 0,
            "status": "used",
            "cache_mode": mode,
            "migrated_url": migrated,
            "sample_lines": sample,
        })
        records.append(rec)
        ratio = ("%.1f%%" % (100.0 * len(domains) / declared)
                 if declared else "-")
        print("[parse] %-22s %-7s parsed=%7d rejected=%3d declared=%-8s "
              "ratio=%-6s version=%s" %
              (src["cache_file"], mode, len(domains), rejected,
               declared if declared is not None else "-", ratio,
               ver if ver is not None else "-"))

    result = compute_tier(args.tier, cfg, records, allow, must)
    final_domains = result["final_domains"]

    if prev_counts is not None:
        prev_n = prev_counts.get(args.tier)
        if is_count_anomaly(prev_n, result["final_count"]):
            raise BlocklistError(format_count_anomaly(
                args.tier, prev_n, result["final_count"], records))

    bin_bytes, bin_sha = write_tier_bin(out_path, final_domains)

    # Provenance manifest (merge tiers; preserve the other tier's entry).
    manifest = {"schema": 1, "tiers": {}}
    if os.path.exists(manifest_path):
        try:
            with open(manifest_path, "r", encoding="utf-8") as f:
                loaded = json.load(f)
            if isinstance(loaded, dict) and isinstance(loaded.get("tiers"), dict):
                manifest = loaded
                manifest.setdefault("schema", 1)
                manifest.setdefault("tiers", {})
        except (OSError, ValueError):
            pass

    def source_entry(r):
        entry = {
            "name": r["name"],
            "url": r["url"],
            "cache_file": r["cache_file"],
            "version_string_from_header": r["version_string_from_header"],
            "declared_entries": r["declared_entries"],
            "contributed_unique": r["contributed_unique"],
            "sha256": r["sha256"],
            "bytes": r["bytes"],
            "fetched_at": r["fetched_at"],
            "license_url": r["license_url"],
            "license": r["license"],
            "copyleft": r["copyleft"],
            "status": r["status"],
        }
        if r.get("migrated_url"):
            entry["migrated_url"] = True
            entry["sample_lines"] = list(r.get("sample_lines", []))
        return entry

    all_records = list(records)
    lic_flags = []
    for r in all_records:
        if r["copyleft"] is True:
            lic_flags.append({
                "cache_file": r["cache_file"],
                "license": r["license"],
                "license_url": r["license_url"],
                "copyleft": True,
            })
        elif r["copyleft"] is None:
            lic_flags.append({
                "cache_file": r["cache_file"],
                "license": r["license"],
                "license_url": r["license_url"],
                "copyleft": None,
            })

    try:
        rel_bin = os.path.relpath(out_path, _REPO_ROOT)
    except ValueError:
        rel_bin = out_path

    active = result["active"]
    corresponding_source = {
        "build_recipe": (
            "python3 tools/make_blocklist.py --tier %s --prefer-cache "
            "--sources lists/sources.%s.txt --tiers-file lists/tiers.json "
            "--allowlist lists/allowlist.txt --must-resolve "
            "lists/must_resolve.txt --out data/blocklist-%s.bin" %
            (args.tier, args.tier, args.tier)),
        "source_urls": [r["url"] for r in active],
        "source_sha256": {r["cache_file"]: r["sha256"] for r in active},
        "sources": [{
            "name": r["name"],
            "url": r["url"],
            "cache_file": r["cache_file"],
            "sha256": r["sha256"],
            "bytes": r["bytes"],
            "license": r["license"],
            "license_url": r["license_url"],
        } for r in active],
        "notice": "lists/NOTICE.md",
        "license": "lists/LICENSE-GPL-3.0.txt",
    }

    entry = {
        "tier": args.tier,
        "target": cfg["target"],
        "hard_cap": cfg["hard_cap"],
        "region_bytes": cfg["region_bytes"],
        "raw_entries": result["raw"],
        "deduped": result["deduped"],
        "pruned": result["pruned"],
        "excluded": result["excluded"],
        "final_count": result["final_count"],
        "count": result["final_count"],
        "bin": rel_bin,
        "bin_bytes": bin_bytes,
        "bytes": bin_bytes,
        "sha256": bin_sha,
        "pct_of_hard_cap": round(100.0 * result["final_count"] / cfg["hard_cap"], 2),
        "sources_used": [r["cache_file"] for r in result["active"]],
        "dropped_sources": [r["cache_file"] for r in result["dropped"]],
        "sources": [source_entry(r) for r in all_records],
        "license_flags": lic_flags,
        "distribution_license": "GPL-3.0",
        "corresponding_source": corresponding_source,
        "warnings": result["warnings"],
    }
    manifest["tiers"][args.tier] = entry
    os.makedirs(os.path.dirname(os.path.abspath(manifest_path)), exist_ok=True)
    with open(manifest_path, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2, sort_keys=False)
        f.write("\n")

    if publish_dir:
        publish_tier_artifacts(
            publish_dir, args.tier, out_path, result["final_count"],
            bin_bytes, bin_sha, all_records)

    # Report table.
    pct = 100.0 * result["final_count"] / cfg["hard_cap"]
    used = ",".join(r["name"] for r in result["active"])
    dropped = ",".join(r["name"] for r in result["dropped"]) or "-"
    print("\n[tier table]")
    print("tier     | sources used                          | raw    | deduped | pruned | excluded | final  | bytes   | % of cap | dropped sources")
    print("%-8s | %-37s | %6d | %7d | %6d | %8d | %6d | %7d | %7.1f%% | %s" %
          (args.tier, used, result["raw"], result["deduped"], result["pruned"],
           result["excluded"], result["final_count"], bin_bytes, pct, dropped))
    expected = HEADER_SIZE + result["final_count"] * 8
    print("ESPH check: bytes=%d == 16 + %d*8 = %d -> %s" %
          (bin_bytes, result["final_count"], expected,
           "OK" if bin_bytes == expected else "MISMATCH"))
    print("wrote %s  sha256=%s" % (rel_bin, bin_sha))
    print("distribution license: GPL-3.0 (compiled data; see lists/NOTICE.md)")

    print("\n[source provenance]")
    for r in all_records:
        print("  %-22s contributed=%7d  bytes=%8d  sha256=%s  [%s] license=%s%s" %
              (r["cache_file"], r["contributed_unique"], r["bytes"],
               r["sha256"], r["status"], r["license"],
               "  ** COPYLEFT **" if r["copyleft"] else ""))
        if r["license_url"]:
            print("    license_url: %s" % r["license_url"])
        print("    version: %s  declared: %s  fetched_at: %s" %
              (r["version_string_from_header"], r["declared_entries"],
               r["fetched_at"]))

    if lic_flags:
        print("\n[license flags]")
        for f in lic_flags:
            if f["copyleft"] is True:
                print("  FLAG: %s is %s (COPYLEFT) — compiled asset "
                      "distributed as GPL-3.0 data (see lists/NOTICE.md; %s)" %
                      (f["cache_file"], f["license"], f["license_url"]))
            else:
                print("  FLAG: %s license unverified (%s)" %
                      (f["cache_file"], f["license"]))

    if result["warnings"]:
        for w in result["warnings"]:
            print("[warn] " + w)
    return 0


def run_legacy(args):
    if args.fetch:
        path = fetch(DEFAULT_URL, args.refresh, args.insecure)
    elif args.input:
        path = args.input
    else:
        if os.path.exists(CACHE_PATH):
            path = CACHE_PATH
            print("[fetch] using cached", path)
        else:
            path = fetch(DEFAULT_URL, False, args.insecure)

    names = set()
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            d = parse_domain(line)
            if d:
                names.add(d)
    total_names = len(names)
    excl = load_exclude(args.exclude) if args.exclude else set()
    if excl:
        kept = {n for n in names if not is_excluded(n, excl)}
        dropped = total_names - len(kept)
        print("[exclude] %d canary rules, %d input domains excluded" % (len(excl), dropped))
        names = kept

    hashes = sorted({fnv1a64(n.encode("ascii")) for n in names})
    if len(hashes) > CAPACITY:
        print("[warn] %d domains exceeds capacity %d; truncating" % (len(hashes), CAPACITY))
        hashes = hashes[:CAPACITY]
    data = make_esph_bytes_from_hashes(hashes)
    tmp = args.out + ".part"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, args.out)

    count = len(hashes)
    expected = HEADER_SIZE + count * 8
    actual = os.path.getsize(args.out)
    print("input domains (deduped): %d" % len(names))
    print("hashes written: %d" % count)
    print("capacity: %d" % CAPACITY)
    print("blocklist.bin: %d bytes (expected %d) %s" %
          (actual, expected, "OK" if actual == expected else "MISMATCH"))
    print('anchor FNV1a64("") = 0x%016x' % fnv1a64(b""))
    return 0 if actual == expected else 1


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--tier", choices=("standard", "max"),
                    help="tiered pipeline mode")
    ap.add_argument("--sources", help="sources config file (tier mode)")
    ap.add_argument("--prefer-cache", action="store_true",
                    help="use existing lists/cache entries (offline-first; default)")
    ap.add_argument("--offline", action="store_true",
                    help="never fetch; fail if a cached source is missing")
    ap.add_argument("--tiers-file", help="tiers JSON (default lists/tiers.json)")
    ap.add_argument("--allowlist", help="allowlist file (default lists/allowlist.txt)")
    ap.add_argument("--must-resolve",
                    help="must-resolve file (default lists/must_resolve.txt)")
    ap.add_argument("--manifest", help="manifest path (default lists/manifest.json)")
    ap.add_argument("--cache-dir", help="cache directory (default lists/cache)")
    ap.add_argument("--publish-dir",
                    help="publish tier blocklist.bin + list-manifest.json here; "
                         "rotates the old bin to blocklist.prev.bin")
    ap.add_argument("--prev-count",
                    help="JSON mapping of previously published counts, e.g. "
                         '{"standard": 222415, "max": 354360}; aborts on >15%% '
                         "deviation")
    # Legacy single-file options (preserved)
    ap.add_argument("--input", help="hosts/plain file to parse (legacy mode)")
    ap.add_argument("--fetch", action="store_true",
                    help="download default list (StevenBlack, legacy mode)")
    ap.add_argument("--refresh", action="store_true",
                    help="force re-download even if cached")
    ap.add_argument("--insecure", action="store_true",
                    help="skip TLS verification when downloading")
    ap.add_argument("--exclude",
                    help="legacy comma-free exclusion file (suffix-matched, e.g. tools/canaries.txt)")
    ap.add_argument("--out", help="output .bin path")
    args = ap.parse_args()

    try:
        if args.tier:
            return build_tier(args)
        if args.out is None:
            args.out = "blocklist.bin"
        return run_legacy(args)
    except BlocklistError as e:
        print("FAIL: " + str(e), file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
