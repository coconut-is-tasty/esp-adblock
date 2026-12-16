# Canary exclusion (anti-adblock nag walls)

Some sites detect a DNS blocker with a **canary**: a first-party request to a
known "adblock-detector" host. If that host resolves to `0.0.0.0`, the site shows
a nag wall ("please disable your ad blocker") or refuses to serve content.

ESP-Adblock blocks by domain, so the fix is to **exclude** those canary domains
from the blocklist while still blocking real third-party ad hosts.

## How to find a site's canary

1. Open the site in Chrome/Edge/Firefox with DevTools → **Network**.
2. Reload the page and filter by **Blocked** / look for requests that failed or
   that resolved to `0.0.0.0` (a red failed request, or a Remote Address of
   `0.0.0.0`).
3. Look for hosts whose name suggests detection: `adblock`, `canary`,
   `detect`, `fundingchoices`, etc.
4. Add that host (one per line) to a canary list file.

## Apply the exclusion list

```sh
python3 tools/make_blocklist.py --fetch --exclude tools/canaries.txt
```

Exclusion is **suffix-matched** (like the blocklist itself): excluding
`example.com` also excludes `sub.example.com`. Bare TLDs are never matched.

The generator prints how many input domains were dropped, so you can verify the
count drops by exactly the excluded entries:

```
[exclude] 4 canary rules, 7 input domains excluded
```

## Upload the regenerated list

With the per-device upload token (from `TOKEN_GET` or the boot log):

```sh
curl -X POST --data-binary @blocklist.bin \
     -H 'X-Blocklist-Token: <your-token>' \
     http://<device-ip>:8080/upload
```

Then confirm the new count with `curl http://<device-ip>:8080/stats` (or the
serial `STATS` command) — the `blocklist` field should equal the new hash count.

## What this does and does not fix

- **Case (a) separate ad host / case (b) third-party tracker** — blocked; canary
  exclusions don't change that.
- **Case (c) same-origin ads** (YouTube, Twitch, Spotify serve ads from the content
  domain) — **DNS cannot block these**. Stack a content blocker such as
  [uBlock Origin](https://github.com/gorhill/uBlock).

The starter `tools/canaries.txt` covers the most common detector hosts; extend it
with any new canary you find for the sites you visit.
