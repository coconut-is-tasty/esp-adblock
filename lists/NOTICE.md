# Blocklist Source Notices and License

ESP-Adblock's **firmware and website code are licensed under the MIT License**
(see the repository `LICENSE`). The **compiled blocklist assets** — the `.bin`
files under `docs/firmware/lists/` and the blocklist binaries distributed via
`release/` — are **aggregated data licensed under GNU GPL-3.0**, because they
include data from GPL-3.0 upstream sources. The GPL-3.0 license is separate from
the MIT license that applies to the code.

- Full GPL-3.0 license text: `lists/LICENSE-GPL-3.0.txt`
  (served alongside the binaries at `docs/firmware/lists/LICENSE-GPL-3.0.txt`)
- Upstream source URLs, versions, checksums, and build recipe:
  `lists/manifest.json` (tiers `standard` and `max`)
- Generator and build recipe: `tools/make_blocklist.py`

## Upstream sources included in the compiled tiers

### StevenBlack hosts (standard tier)

- Source name: StevenBlack/hosts
- URL: https://raw.githubusercontent.com/StevenBlack/hosts/master/hosts
- Version (header): 18 December 2026 03:38:43 (UTC)
- License: MIT — https://github.com/StevenBlack/hosts/blob/master/license.txt

### HaGeZi's Multi NORMAL (standard tier)

- Source name: HaGeZi's Multi NORMAL (`hagezi_multi.txt`)
- URL: https://raw.githubusercontent.com/hagezi/dns-blocklists/main/wildcard/multi-onlydomains.txt
- Version (header): 2026.1218.0744.58
- License: GPL-3.0 — https://github.com/hagezi/dns-blocklists/blob/main/LICENSE

### HaGeZi's Multi PRO (max tier)

- Source name: HaGeZi's Multi PRO (`hagezi_pro.txt`)
- URL: https://raw.githubusercontent.com/hagezi/dns-blocklists/main/wildcard/pro-onlydomains.txt
- Version (header): 2026.1218.0746.19
- License: GPL-3.0 — https://github.com/hagezi/dns-blocklists/blob/main/LICENSE

### OISD small (standard tier)

- Source name: OISD small (`oisd_small.txt`)
- URL: https://raw.githubusercontent.com/sjhgvr/oisd/main/domainswild2_small.txt
- Version (header): 202612180905
- License: GPL-3.0 — https://github.com/sjhgvr/oisd/blob/main/LICENSE

### OISD big (max tier)

- Source name: OISD big (`oisd_big.txt`)
- URL: https://raw.githubusercontent.com/sjhgvr/oisd/main/domainswild2_big.txt
- Version (header): 202612181007
- License: GPL-3.0 — https://github.com/sjhgvr/oisd/blob/main/LICENSE

## Sources intentionally not included

### Peter Lowe's Adservers list (removed 2026-12-18)

- Source name: Peter Lowe's Adservers (`peterlowe.txt`)
- URL: https://pgl.yoyo.org/adservers/serverlist.php?hostformat=hosts&showintro=0&mimetype=plaintext
- Version (header): Fri, 18 Dec 2026 10:03:39 GMT
- License: custom McRae General Public License v4.r53 (non-commercial) —
  https://pgl.yoyo.org/license/
- Status: removed from the standard tier because its non-commercial license is
  incompatible with distributing the compiled public blocklist.

### URLhaus hostfile (disabled 2026-12-18)

- Source name: URLhaus hostfile (`urlhaus.txt`, not cached)
- URL: https://urlhaus.abuse.ch/downloads/hostfile/
- Version: unavailable — legacy endpoint returns HTTP 410 Gone; file exports
  require an `Auth-Key` since 2026-10-21
- License: abuse.ch Terms of Use — https://abuse.ch/terms-of-use/
- Status: not included in the standard tier.

## Corresponding source

The exact upstream source URLs and SHA-256 checksums for each tier's active
sources are recorded in `lists/manifest.json` under each tier's
`corresponding_source` object, together with the reproducible build recipe.
The generator (`tools/make_blocklist.py`) is distributed under the repository's
MIT license; the compiled blocklist data it produces is distributed under
GPL-3.0.
