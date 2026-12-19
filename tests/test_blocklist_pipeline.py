#!/usr/bin/env python3
"""Host tests for the M8 tiered blocklist pipeline (stdlib only, offline)."""
import contextlib
import hashlib
import io
import json
import os
import struct
import sys
import tempfile
import unittest

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools"))
import make_blocklist as mb  # noqa: E402
import gen_embedded as ge  # noqa: E402


class NormalizeTests(unittest.TestCase):
    def test_trailing_dot_and_case(self):
        self.assertEqual(mb.validate_domain("Example.COM."), "example.com")
        self.assertEqual(mb.validate_domain("  Ads.Example.COM.  "), "ads.example.com")

    def test_idn_punycode_allowed_unicode_rejected(self):
        self.assertEqual(mb.validate_domain("xn--bcher-kva.example"),
                         "xn--bcher-kva.example")
        self.assertEqual(mb.validate_domain("XN--BCHER-KVA.EXAMPLE."),
                         "xn--bcher-kva.example")
        self.assertEqual(mb.validate_domain("xn--90a3ac.xn--p1ai"),
                         "xn--90a3ac.xn--p1ai")
        self.assertIsNone(mb.validate_domain("bücher.example"))
        self.assertIsNone(mb.validate_domain("例え.jp"))

    def test_charset_and_structure_rejections(self):
        bad = [
            "",
            "localhost",
            "local",
            "broadcasthost",
            "localhost.localdomain",
            "1.2.3.4",
            "2001:db8::1",
            "example",              # no dot
            ".example.com",         # empty label
            "example..com",         # empty label
            "a b.com",              # space
            "https://example.com",  # scheme/path
            "example.com/path",     # URL path
            "example.com:8080",     # colon
            "*.example.com",        # wildcard
            "|example.com",
            "||example.com^",
            "example.com$third-party",
            "user@example.com",
            "a" * 64 + ".com",      # label > 63
            ".".join(["a" * 60, "b" * 60, "c" * 60, "d" * 60, "e" * 20]),
        ]
        for raw in bad:
            with self.subTest(raw=raw):
                self.assertIsNone(mb.validate_domain(raw))

    def test_hosts_domain_records_and_comment_skips(self):
        self.assertEqual(mb.parse_record("0.0.0.0 Ads.Example.com # x", "hosts"), None)
        self.assertEqual(mb.parse_record("0.0.0.0 Ads.Example.com", "hosts"),
                         "ads.example.com")
        self.assertEqual(mb.parse_record("127.0.0.1 tracker.example.", "hosts"),
                         "tracker.example")
        self.assertEqual(mb.parse_record("0.0.0.0 localhost", "hosts"), None)
        self.assertIsNone(mb.parse_record("# 0.0.0.0 ads.example.com", "hosts"))
        self.assertIsNone(mb.parse_record("! adblock comment", "domains"))
        self.assertEqual(mb.parse_record("  tracker.example.  ", "domains"),
                         "tracker.example")
        self.assertIsNone(mb.parse_record("*.tracker.example", "domains"))
        self.assertIsNone(mb.parse_record("||tracker.example^", "domains"))
        self.assertIsNone(mb.parse_record("0.0.0.0 tracker.example", "domains"))
        # Real-world host beginning with "localhost." is not a local-only name.
        self.assertEqual(mb.validate_domain("localhost.sensic.net"),
                         "localhost.sensic.net")

    def test_hosts_comments_and_local_names_are_skipped(self):
        self.assertIsNone(mb.validate_domain("localhost"))
        self.assertIsNone(mb.validate_domain("local"))
        self.assertIsNone(mb.validate_domain("broadcasthost"))
        self.assertIsNone(mb.validate_domain("localhost.localdomain"))
        self.assertIsNone(mb.validate_domain("127.0.0.1"))


class PruneAndAllowTests(unittest.TestCase):
    def test_prune_parent_present(self):
        self.assertEqual(mb.prune_redundant({"example.com", "ads.example.com"}),
                         {"example.com"})

    def test_prune_parent_absent_kept(self):
        self.assertEqual(mb.prune_redundant({"ads.example.com"}),
                         {"ads.example.com"})

    def test_prune_multi_level(self):
        self.assertEqual(
            mb.prune_redundant({"example.com", "b.example.com",
                                "a.b.example.com"}),
            {"example.com"})
        self.assertEqual(
            mb.prune_redundant({"b.example.com", "a.b.example.com"}),
            {"b.example.com"})
        self.assertEqual(
            mb.prune_redundant({"a.b.c.example.com"}),
            {"a.b.c.example.com"})
        # No invented parents: only descendants are present.
        self.assertEqual(
            mb.prune_redundant({"a.b.example.com", "c.d.example.com"}),
            {"a.b.example.com", "c.d.example.com"})

    def test_allowlist_suffix(self):
        allow = {"example.com", "blockadblock.com"}
        self.assertTrue(mb.is_excluded("example.com", allow))
        self.assertTrue(mb.is_excluded("ads.example.com", allow))
        self.assertTrue(mb.is_excluded("a.b.example.com", allow))
        self.assertFalse(mb.is_excluded("notexample.com", allow))
        self.assertFalse(mb.is_excluded("example.com.evil.test", allow))
        self.assertEqual(
            {d for d in {"example.com", "ads.example.com", "allowed.test"}
             if not mb.is_excluded(d, allow)},
            {"allowed.test"})
        self.assertFalse(mb.is_excluded("example.com", {"com"}))


class CapAndMustResolveTests(unittest.TestCase):
    def _rec(self, name, domains):
        return {
            "name": name,
            "url": "https://example.invalid/" + name,
            "cache_file": name + ".txt",
            "domains": set(domains),
        }

    def _cfg(self, target, hard_cap):
        return {"target": target, "hard_cap": hard_cap,
                "region_bytes": 16 + hard_cap * 8}

    def test_cap_overflow_drops_whole_lowest_priority_sources(self):
        recs = [
            self._rec("top", ["a.com", "b.com"]),
            self._rec("mid", ["c.com", "d.com"]),
            self._rec("low", ["e.com", "f.com"]),
        ]
        # 6 final > cap 3: drop low (4 remain) > 3: drop mid (2 remain).
        res = mb.compute_tier("t", self._cfg(2, 3), recs, set(), [])
        self.assertEqual(res["final_domains"], {"a.com", "b.com"})
        self.assertEqual(res["final_count"], 2)
        self.assertEqual([r["cache_file"] for r in res["active"]], ["top.txt"])
        self.assertEqual([r["cache_file"] for r in res["dropped"]],
                         ["low.txt", "mid.txt"])
        # Snapshot metrics describe the remaining active sources.
        self.assertEqual(res["raw"], 2)
        self.assertEqual(res["deduped"], 2)
        self.assertEqual(res["pruned"], 2)
        self.assertEqual(res["excluded"], 0)
        self.assertEqual([r["contributed_unique"] for r in res["active"]], [2])
        self.assertEqual([r["contributed_unique"] for r in res["dropped"]],
                         [0, 0])
        self.assertEqual([r["status"] for r in res["dropped"]],
                         ["dropped-cap", "dropped-cap"])
        self.assertEqual(res["warnings"], [])

    def test_cap_drop_keeps_overlapping_higher_priority_domains(self):
        recs = [
            self._rec("top", ["a.com", "shared.com"]),
            self._rec("low", ["shared.com", "b.com", "c.com"]),
        ]
        res = mb.compute_tier("t", self._cfg(3, 2), recs, set(), [])
        self.assertEqual(res["final_domains"], {"a.com", "shared.com"})
        self.assertEqual([r["cache_file"] for r in res["dropped"]], ["low.txt"])

    def test_cap_fails_loudly_when_only_top_source_overflows(self):
        recs = [self._rec("top", ["a.com", "b.com", "c.com"])]
        with self.assertRaises(mb.BlocklistError) as cm:
            mb.compute_tier("t", self._cfg(1, 2), recs, set(), [])
        self.assertIn("hard_cap 2", str(cm.exception))
        self.assertIn("top.txt", str(cm.exception))

    def test_target_warning_above_target(self):
        recs = [self._rec("top", ["a.com", "b.com"])]
        res = mb.compute_tier("t", self._cfg(1, 10), recs, set(), [])
        self.assertEqual(len(res["warnings"]), 1)
        self.assertIn("exceeds target 1", res["warnings"][0])

    def test_must_resolve_failure_path_names_domain_and_source(self):
        recs = [
            self._rec("safe", ["ads.example"]),
            self._rec("offender", ["apple.com", "push.apple.com"]),
        ]
        # Parent suffix apple.com in final set must fail request push.apple.com.
        with self.assertRaises(mb.BlocklistError) as cm:
            mb.compute_tier("t", self._cfg(100, 100), recs, set(),
                            ["push.apple.com"])
        msg = str(cm.exception)
        self.assertIn("push.apple.com", msg)
        self.assertIn("apple.com", msg)
        self.assertIn("offender.txt", msg)

    def test_must_resolve_exact_and_parent_checks(self):
        recs = [self._rec("src", ["example.com", "sub.example.com"])]
        with self.assertRaises(mb.BlocklistError):
            mb.compute_tier("t", self._cfg(100, 100), recs, set(), ["example.com"])
        # Allowlisting the canary/allowed domain lets it resolve.
        res = mb.compute_tier("t", self._cfg(100, 100), recs,
                              {"example.com"}, ["example.com"])
        self.assertEqual(res["final_domains"], set())

    def test_build_tier_must_resolve_fails_before_writing_bin(self):
        with tempfile.TemporaryDirectory() as td:
            cache = os.path.join(td, "cache")
            os.makedirs(cache)
            with open(os.path.join(cache, "s.txt"), "w", encoding="utf-8") as f:
                f.write("0.0.0.0 apple.com\n0.0.0.0 ads.example.com\n")
            sources = os.path.join(td, "sources.txt")
            with open(sources, "w", encoding="utf-8") as f:
                f.write("hosts https://example.invalid/s s.txt\n")
            allow = os.path.join(td, "allow.txt")
            open(allow, "w").close()
            must = os.path.join(td, "must.txt")
            with open(must, "w", encoding="utf-8") as f:
                f.write("push.apple.com\n")
            tiers = os.path.join(td, "tiers.json")
            with open(tiers, "w", encoding="utf-8") as f:
                json.dump({"standard": {"target": 100, "hard_cap": 100,
                                        "region_bytes": 16 + 800},
                           "max": {"target": 100, "hard_cap": 100,
                                   "region_bytes": 16 + 800}}, f)
            out = os.path.join(td, "out.bin")
            manifest = os.path.join(td, "manifest.json")
            args = type("Args", (), {
                "tier": "standard", "sources": sources,
                "tiers_file": tiers, "allowlist": allow,
                "must_resolve": must, "manifest": manifest,
                "out": out, "cache_dir": cache, "offline": True,
                "refresh": False, "insecure": False,
            })()
            with self.assertRaises(mb.BlocklistError) as cm:
                with contextlib.redirect_stdout(io.StringIO()):
                    mb.build_tier(args)
            self.assertIn("push.apple.com", str(cm.exception))
            self.assertFalse(os.path.exists(out))
            self.assertFalse(os.path.exists(manifest))


class HeaderRoundTripTests(unittest.TestCase):
    def test_esph_header_and_sorted_hash_round_trip(self):
        domains = {"ads.example.com", "tracker.example", "xn--bcher-kva.example"}
        hashes = sorted(mb.fnv1a64(d.encode("ascii")) for d in domains)
        data = mb.make_esph_bytes_from_hashes(hashes)
        self.assertEqual(len(data), 16 + 8 * len(hashes))
        magic, version, count, reserved = struct.unpack_from("<4sIII", data, 0)
        self.assertEqual(magic, b"ESPH")
        self.assertEqual(version, 1)
        self.assertEqual(count, len(hashes))
        self.assertEqual(reserved, 0)
        got = list(struct.unpack_from("<%dQ" % count, data, 16))
        self.assertEqual(got, hashes)
        self.assertEqual(got, sorted(got))

    def test_write_tier_bin_round_trip_and_sha(self):
        domains = {"a.example", "b.example", "c.example"}
        with tempfile.TemporaryDirectory() as td:
            path = os.path.join(td, "blocklist.bin")
            nbytes, digest = mb.write_tier_bin(path, domains)
            with open(path, "rb") as f:
                data = f.read()
            self.assertEqual(nbytes, len(data))
            self.assertEqual(len(data), 16 + 8 * len(domains))
            self.assertEqual(digest, hashlib.sha256(data).hexdigest())
            magic, version, count, reserved = struct.unpack_from("<4sIII", data, 0)
            self.assertEqual((magic, version, count, reserved),
                             (b"ESPH", 1, len(domains), 0))
            hashes = struct.unpack_from("<%dQ" % count, data, 16)
            self.assertEqual(list(hashes),
                             sorted(mb.fnv1a64(d.encode("ascii"))
                                    for d in domains))

    def test_build_tier_end_to_end_manifest_provenance(self):
        with tempfile.TemporaryDirectory() as td:
            cache = os.path.join(td, "cache")
            os.makedirs(cache)
            with open(os.path.join(cache, "one.txt"), "w",
                      encoding="utf-8") as f:
                f.write("# Version: test-1\n# Entries: 2\n"
                        "0.0.0.0 parent.example\n0.0.0.0 child.parent.example\n")
            with open(os.path.join(cache, "two.txt"), "w",
                      encoding="utf-8") as f:
                f.write("# Version: test-2\n# Entries: 1\nbare.example\n")
            sources = os.path.join(td, "sources.txt")
            with open(sources, "w", encoding="utf-8") as f:
                f.write("hosts https://example.invalid/one one.txt\n"
                        "domains https://example.invalid/two two.txt\n")
            allow = os.path.join(td, "allow.txt")
            open(allow, "w").close()
            must = os.path.join(td, "must.txt")
            with open(must, "w", encoding="utf-8") as f:
                f.write("unrelated.example\n")
            tiers = os.path.join(td, "tiers.json")
            with open(tiers, "w", encoding="utf-8") as f:
                json.dump({"standard": {"target": 10, "hard_cap": 10,
                                        "region_bytes": 16 + 80},
                           "max": {"target": 10, "hard_cap": 10,
                                   "region_bytes": 16 + 80}}, f)
            out = os.path.join(td, "out.bin")
            manifest = os.path.join(td, "manifest.json")
            args = type("Args", (), {
                "tier": "standard", "sources": sources,
                "tiers_file": tiers, "allowlist": allow,
                "must_resolve": must, "manifest": manifest,
                "out": out, "cache_dir": cache, "offline": True,
                "refresh": False, "insecure": False,
            })()
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(mb.build_tier(args), 0)
            with open(out, "rb") as f:
                data = f.read()
            self.assertEqual(len(data), 16 + 8 * 2)
            with open(manifest, "r", encoding="utf-8") as f:
                m = json.load(f)
            t = m["tiers"]["standard"]
            self.assertEqual(t["final_count"], 2)
            self.assertEqual(t["bin_bytes"], len(data))
            self.assertEqual(t["sha256"], hashlib.sha256(data).hexdigest())
            self.assertEqual(t["raw_entries"], 3)
            self.assertEqual(t["deduped"], 3)
            self.assertEqual(t["pruned"], 2)
            self.assertEqual(t["excluded"], 0)
            self.assertEqual(t["sources_used"], ["one.txt", "two.txt"])
            self.assertEqual(t["dropped_sources"], [])
            one, two = t["sources"]
            self.assertEqual(one["name"], "one")
            self.assertEqual(one["url"], "https://example.invalid/one")
            self.assertEqual(one["cache_file"], "one.txt")
            self.assertEqual(one["version_string_from_header"], "test-1")
            self.assertEqual(one["declared_entries"], 2)
            self.assertEqual(one["contributed_unique"], 1)
            self.assertEqual(one["sha256"], mb.sha256_file(
                os.path.join(cache, "one.txt")))
            self.assertTrue(one["fetched_at"].endswith("Z"))
            self.assertIn("license_url", one)
            self.assertEqual(two["contributed_unique"], 1)
            self.assertEqual(t["distribution_license"], "GPL-3.0")
            cs = t["corresponding_source"]
            self.assertIn("--tier standard", cs["build_recipe"])
            self.assertEqual(cs["source_urls"],
                             ["https://example.invalid/one",
                              "https://example.invalid/two"])
            self.assertEqual(cs["source_sha256"], {
                "one.txt": one["sha256"], "two.txt": two["sha256"]})
            self.assertEqual(cs["notice"], "lists/NOTICE.md")
            self.assertEqual(cs["license"], "lists/LICENSE-GPL-3.0.txt")

    def _run_build_with_cache(self, td, source_lines, header="# Entries: 100\n",
                              url="https://example.invalid/wildcard/multi-onlydomains.txt"):
        cache = os.path.join(td, "cache")
        os.makedirs(cache)
        with open(os.path.join(cache, "src.txt"), "w", encoding="utf-8") as f:
            f.write(header + source_lines)
        sources = os.path.join(td, "sources.txt")
        with open(sources, "w", encoding="utf-8") as f:
            f.write("domains %s src.txt\n" % url)
        allow = os.path.join(td, "allow.txt")
        open(allow, "w").close()
        must = os.path.join(td, "must.txt")
        open(must, "w").close()
        tiers = os.path.join(td, "tiers.json")
        with open(tiers, "w", encoding="utf-8") as f:
            json.dump({"standard": {"target": 1000, "hard_cap": 1000,
                                    "region_bytes": 16 + 8000},
                       "max": {"target": 1000, "hard_cap": 1000,
                               "region_bytes": 16 + 8000}}, f)
        out = os.path.join(td, "out.bin")
        manifest = os.path.join(td, "manifest.json")
        args = type("Args", (), {
            "tier": "standard", "sources": sources,
            "tiers_file": tiers, "allowlist": allow,
            "must_resolve": must, "manifest": manifest,
            "out": out, "cache_dir": cache, "offline": True,
            "refresh": False, "insecure": False,
        })()
        return args, out, manifest

    def test_wildcard_and_plus_dot_lines_fail_naming_source(self):
        with tempfile.TemporaryDirectory() as td:
            for bad in ("*.example.com", "+.example.com"):
                with self.subTest(bad=bad):
                    path = os.path.join(td, "drift.txt")
                    with open(path, "w", encoding="utf-8") as f:
                        f.write("# comment\ngood.example\n%s\n" % bad)
                    with self.assertRaises(mb.BlocklistError) as cm:
                        mb.load_source_domains(path, "domains",
                                               "hagezi_multi.txt")
                    msg = str(cm.exception)
                    self.assertIn("format drift", msg)
                    self.assertIn("hagezi_multi.txt", msg)
                    self.assertIn(bad[:2], msg)

    def test_declared_count_must_be_at_least_95_percent(self):
        with tempfile.TemporaryDirectory() as td:
            lines = "\n".join("d%03d.example" % i for i in range(94)) + "\n"
            args, out, manifest = self._run_build_with_cache(td, lines)
            with self.assertRaises(mb.BlocklistError) as cm:
                with contextlib.redirect_stdout(io.StringIO()):
                    mb.build_tier(args)
            msg = str(cm.exception)
            self.assertIn("format drift", msg)
            self.assertIn("src.txt", msg)
            self.assertIn("parsed 94", msg)
            self.assertIn("declared header count 100", msg)
            self.assertFalse(os.path.exists(out))
            self.assertFalse(os.path.exists(manifest))

        with tempfile.TemporaryDirectory() as td:
            lines = "\n".join("d%03d.example" % i for i in range(95)) + "\n"
            args, out, manifest = self._run_build_with_cache(td, lines)
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(mb.build_tier(args), 0)
            self.assertTrue(os.path.exists(out))
            self.assertTrue(os.path.exists(manifest))

    def test_migrated_url_samples_and_license_manifest_fields(self):
        with tempfile.TemporaryDirectory() as td:
            comments = "# header\n# Number of entries: 25\n\n"
            domains = "\n".join("d%02d.example" % i for i in range(25)) + "\n"
            args, out, manifest = self._run_build_with_cache(
                td, domains, header=comments)
            with contextlib.redirect_stdout(io.StringIO()) as buf:
                self.assertEqual(mb.build_tier(args), 0)
            log = buf.getvalue()
            self.assertIn("declared=25", log)
            self.assertIn("parsed=", log)
            with open(manifest, "r", encoding="utf-8") as f:
                m = json.load(f)
            t = m["tiers"]["standard"]
            src = t["sources"][0]
            self.assertTrue(src["migrated_url"])
            self.assertEqual(len(src["sample_lines"]), 20)
            self.assertEqual(src["sample_lines"][0], "d00.example")
            self.assertEqual(src["sample_lines"][-1], "d19.example")
            self.assertEqual(t["distribution_license"], "GPL-3.0")
            self.assertEqual(
                t["corresponding_source"]["source_urls"],
                ["https://example.invalid/wildcard/multi-onlydomains.txt"])
            self.assertIn("src.txt",
                          t["corresponding_source"]["source_sha256"])


class PublishGateAndRotationTests(unittest.TestCase):
    def test_count_anomaly_gate_threshold_and_directions(self):
        # Exactly 15% is allowed; strictly greater than 15% is an anomaly.
        self.assertFalse(mb.is_count_anomaly(1000, 1150))
        self.assertTrue(mb.is_count_anomaly(1000, 1151))
        self.assertFalse(mb.is_count_anomaly(1000, 850))
        self.assertTrue(mb.is_count_anomaly(1000, 849))
        # First publish / missing baseline never trips the gate.
        self.assertFalse(mb.is_count_anomaly(None, 222415))
        # A published count of zero cannot absorb any positive result.
        self.assertTrue(mb.is_count_anomaly(0, 1))
        self.assertIsNone(mb.count_deviation_fraction(None, 5))

    def test_format_count_anomaly_names_counts_and_contributions(self):
        records = [
            {"name": "stevenblack", "cache_file": "stevenblack.txt",
             "contributed_unique": 45000, "declared_entries": 91974,
             "status": "used"},
            {"name": "oisd_small", "cache_file": "oisd_small.txt",
             "contributed_unique": 0, "declared_entries": 69234,
             "status": "dropped-cap"},
        ]
        msg = mb.format_count_anomaly("standard", 222415, 300000, records)
        self.assertIn("blocklist count anomaly: standard", msg)
        self.assertIn("prev=222415", msg)
        self.assertIn("new=300000", msg)
        self.assertIn("stevenblack=45000", msg)
        self.assertIn("oisd_small=0", msg)

    def test_load_prev_counts_hook_validates_shape(self):
        with tempfile.TemporaryDirectory() as td:
            good = os.path.join(td, "good.json")
            with open(good, "w", encoding="utf-8") as f:
                json.dump({"standard": 222415, "max": None}, f)
            self.assertEqual(mb.load_prev_counts(good),
                             {"standard": 222415, "max": None})
            bad = os.path.join(td, "bad.json")
            with open(bad, "w", encoding="utf-8") as f:
                json.dump({"standard": True}, f)
            with self.assertRaises(mb.BlocklistError):
                mb.load_prev_counts(bad)

    def _build_args(self, td, domains, prev_path=None, publish_dir=None):
        cache = os.path.join(td, "cache")
        os.makedirs(cache, exist_ok=True)
        with open(os.path.join(cache, "src.txt"), "w", encoding="utf-8") as f:
            for d in domains:
                f.write("bare.%s\n" % d)
        sources = os.path.join(td, "sources.txt")
        with open(sources, "w", encoding="utf-8") as f:
            f.write("domains https://example.invalid/src src.txt\n")
        allow = os.path.join(td, "allow.txt")
        open(allow, "w").close()
        must = os.path.join(td, "must.txt")
        open(must, "w").close()
        tiers = os.path.join(td, "tiers.json")
        with open(tiers, "w", encoding="utf-8") as f:
            json.dump({"standard": {"target": 100, "hard_cap": 100,
                                    "region_bytes": 16 + 800},
                       "max": {"target": 100, "hard_cap": 100,
                               "region_bytes": 16 + 800}}, f)
        args = type("Args", (), {
            "tier": "standard", "sources": sources,
            "tiers_file": tiers, "allowlist": allow,
            "must_resolve": must,
            "manifest": os.path.join(td, "lists-manifest.json"),
            "out": os.path.join(td, "out.bin"),
            "cache_dir": cache, "offline": True,
            "refresh": False, "insecure": False,
        })()
        if prev_path is not None:
            args.prev_count = prev_path
        if publish_dir is not None:
            args.publish_dir = publish_dir
        return args

    def test_prev_count_hook_aborts_anomaly_before_outputs(self):
        with tempfile.TemporaryDirectory() as td:
            prev_path = os.path.join(td, "prev.json")
            with open(prev_path, "w", encoding="utf-8") as f:
                json.dump({"standard": 10}, f)
            pub = os.path.join(td, "published")
            args = self._build_args(
                td, ["d%02d.example" % i for i in range(20)],
                prev_path=prev_path, publish_dir=pub)
            with self.assertRaises(mb.BlocklistError) as cm:
                with contextlib.redirect_stdout(io.StringIO()):
                    mb.build_tier(args)
            msg = str(cm.exception)
            self.assertIn("count anomaly: standard", msg)
            self.assertIn("prev=10", msg)
            self.assertIn("new=20", msg)
            self.assertIn("src=20", msg)
            self.assertFalse(os.path.exists(args.out))
            self.assertFalse(os.path.exists(args.manifest))
            self.assertFalse(os.path.exists(pub))

            # Within the 15% threshold the build and publish proceed.
            with open(prev_path, "w", encoding="utf-8") as f:
                json.dump({"standard": 18}, f)
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(mb.build_tier(args), 0)
            self.assertTrue(os.path.exists(args.out))
            self.assertTrue(os.path.exists(
                os.path.join(pub, "blocklist.bin")))
            self.assertTrue(os.path.exists(
                os.path.join(pub, "list-manifest.json")))

    def test_publish_rotation_and_list_manifest_schema(self):
        records = [{
            "name": "hagezi_multi",
            "version_string_from_header": "2026.1218.0744.58",
            "sha256": "1" * 64,
            "contributed_unique": 168522,
        }, {
            "name": "oisd_small",
            "version_string_from_header": "202612180905",
            "sha256": "2" * 64,
            "contributed_unique": 8787,
        }]
        with tempfile.TemporaryDirectory() as td:
            pub = os.path.join(td, "standard")
            new1 = os.path.join(td, "new-standard-1.bin")
            with open(new1, "wb") as f:
                f.write(b"ESPH-new-tier-1")
            with open(new1, "rb") as f:
                data1 = f.read()
            sha1 = hashlib.sha256(data1).hexdigest()

            # First publish: no previous artifact to rotate.
            m1 = mb.publish_tier_artifacts(
                pub, "standard", new1, 20, len(data1), sha1, records,
                published_at="2026-12-19T05:00:00Z")
            self.assertFalse(os.path.exists(
                os.path.join(pub, "blocklist.prev.bin")))
            self.assertIsNone(m1["prev_sha256"])
            self.assertEqual(
                set(m1.keys()),
                {"tier", "count", "bytes", "sha256", "published_at",
                 "prev_sha256", "sources"})
            self.assertEqual(m1["sources"], [{
                "name": "hagezi_multi",
                "version": "2026.1218.0744.58",
                "sha256": "1" * 64,
                "contributed": 168522,
            }, {
                "name": "oisd_small",
                "version": "202612180905",
                "sha256": "2" * 64,
                "contributed": 8787,
            }])
            with open(os.path.join(pub, "blocklist.bin"), "rb") as f:
                self.assertEqual(f.read(), data1)
            with open(os.path.join(pub, "list-manifest.json"),
                      encoding="utf-8") as f:
                self.assertEqual(json.load(f), m1)

            # Second publish rotates the first bin into blocklist.prev.bin.
            new2 = os.path.join(td, "new-standard-2.bin")
            with open(new2, "wb") as f:
                f.write(b"ESPH-new-tier-2-longer")
            with open(new2, "rb") as f:
                data2 = f.read()
            sha2 = hashlib.sha256(data2).hexdigest()
            m2 = mb.publish_tier_artifacts(
                pub, "standard", new2, 21, len(data2), sha2, records,
                published_at="2027-01-01T05:00:00Z")
            self.assertEqual(m2["prev_sha256"], sha1)
            with open(os.path.join(pub, "blocklist.prev.bin"), "rb") as f:
                self.assertEqual(f.read(), data1)
            with open(os.path.join(pub, "blocklist.bin"), "rb") as f:
                self.assertEqual(f.read(), data2)
            with open(os.path.join(pub, "list-manifest.json"),
                      encoding="utf-8") as f:
                self.assertEqual(json.load(f), m2)

    def test_plan_publish_rotation_is_pure(self):
        p0 = mb.plan_publish_rotation("/tmp/pub/standard", False, None)
        self.assertFalse(p0["rotate_prev"])
        self.assertIsNone(p0["prev_sha256"])
        self.assertEqual(p0["bin_path"],
                         "/tmp/pub/standard/blocklist.bin")
        self.assertEqual(p0["prev_path"],
                         "/tmp/pub/standard/blocklist.prev.bin")
        self.assertEqual(p0["manifest_path"],
                         "/tmp/pub/standard/list-manifest.json")
        p1 = mb.plan_publish_rotation("/tmp/pub/standard", True, "abc123")
        self.assertTrue(p1["rotate_prev"])
        self.assertEqual(p1["prev_sha256"], "abc123")


class GenEmbeddedTests(unittest.TestCase):
    def test_read_names_normalizes_and_skips_comments(self):
        with tempfile.TemporaryDirectory() as td:
            seed = os.path.join(td, "seed.txt")
            with open(seed, "w", encoding="utf-8") as f:
                f.write("# comment\n\nExample.COM.\n  ads.example.com  # tail\n"
                        "EXAMPLE.com\nbad\n")
            self.assertEqual(ge.read_names(seed),
                             {"example.com", "ads.example.com"})

    def test_generated_tables_match_repo_sources(self):
        must_path = os.path.join(REPO_ROOT, "lists", "must_resolve.txt")
        must_names = ge.read_names(must_path)
        self.assertGreaterEqual(len(must_names), 20)
        self.assertIn("accounts.google.com", must_names)
        self.assertIn("apple.com", must_names)
        with tempfile.TemporaryDirectory() as td:
            out = os.path.join(td, "must_resolve.c")
            self.assertEqual(ge.write_must_resolve(must_names, out),
                             len(must_names))
            with open(out, encoding="utf-8") as f:
                generated = f.read()
            with open(os.path.join(REPO_ROOT, "src", "must_resolve.c"),
                      encoding="utf-8") as f:
                committed = f.read()
            self.assertEqual(generated, committed)
            # Sorted and deduplicated output order.
            lines = [line for line in generated.splitlines()
                     if line.startswith('    "')]
            self.assertEqual(lines, sorted(set(lines)))

            seed = os.path.join(REPO_ROOT, "tools", "seed_domains.txt")
            names = ge.read_names(seed)
            out2 = os.path.join(td, "embedded_list.c")
            self.assertEqual(ge.write_embedded(
                names, out2, os.path.basename(seed)), len(
                    {ge.fnv1a64(n.encode("ascii")) for n in names}))
            with open(out2, encoding="utf-8") as f:
                generated2 = f.read()
            with open(os.path.join(REPO_ROOT, "src", "embedded_list.c"),
                      encoding="utf-8") as f:
                committed2 = f.read()
            self.assertEqual(generated2, committed2)


if __name__ == "__main__":
    unittest.main(verbosity=2)
