# SPDX-License-Identifier: MIT
"""Tests for tools/ax/axlog.py (W12) against docs/ax/LOGGING.md (W05).

Host-only, stdlib unittest. Two groups:
  * SpecValidatorTests: check the LOGGING.md validation checklist itself against
    fixtures in tests/ax/fixtures/w14/ (no tool code involved).
  * AxlogToolTests: exercise the tool. Tests marked "spec" assert LOGGING.md
    behaviour and fail until axlog.py conforms.
Run: python3 -m unittest discover -s tests/ax -p 'test_axlog.py'
"""
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import unittest
from contextlib import redirect_stderr, redirect_stdout

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
FIX = os.path.join(HERE, "fixtures", "w14")
AXLOG = os.path.join(ROOT, "tools", "ax", "axlog.py")
sys.path.insert(0, os.path.join(ROOT, "tools", "ax"))

import axlog  # noqa: E402

TS_RE = re.compile(r"^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}Z$")
TXN_RE = re.compile(r"^\d{8}T\d{6}Z-[0-9a-f]{6}$")
CRED_RE = re.compile(r"://[^/@\s]+:[^/@\s]+@")
REQUIRED = ("v", "ts", "seq", "event", "level")
LEVELS = ("debug", "info", "warn", "error")


def validate(lines, allow_unmatched_begin=False):
    """Apply the LOGGING.md validation checklist. Returns a list of problems."""
    problems = []
    last_seq = 0
    open_txn = set()
    for n, raw in enumerate(lines, 1):
        if not raw.strip():
            continue
        try:
            rec = json.loads(raw)
        except ValueError:
            problems.append("line %d: invalid JSON" % n)
            continue
        if not isinstance(rec, dict):
            problems.append("line %d: not an object" % n)
            continue
        for f in REQUIRED:
            if f not in rec:
                problems.append("line %d: missing %s" % (n, f))
        if rec.get("level") not in LEVELS:
            problems.append("line %d: bad level" % n)
        if "ts" in rec and not TS_RE.match(str(rec["ts"])):
            problems.append("line %d: bad ts" % n)
        if isinstance(rec.get("seq"), int):
            if rec["seq"] <= last_seq:
                problems.append("line %d: seq not increasing" % n)
            last_seq = rec["seq"]
        if "txn" in rec and not TXN_RE.match(str(rec["txn"])):
            problems.append("line %d: bad txn id" % n)
        if CRED_RE.search(raw):
            problems.append("line %d: credentials in URL" % n)
        if rec.get("event") == "txn.begin":
            open_txn.add(rec.get("txn"))
        elif rec.get("event") == "txn.end":
            open_txn.discard(rec.get("txn"))
    if open_txn and not allow_unmatched_begin:
        problems.append("txn.begin without txn.end: %s" % sorted(open_txn))
    return problems


def fixture_lines(name):
    with open(os.path.join(FIX, name), encoding="utf-8") as f:
        return f.read().split("\n")


class SpecValidatorTests(unittest.TestCase):
    def test_good_fixture_passes_checklist(self):
        self.assertEqual(validate(fixture_lines("log_good.jsonl")), [])

    def test_crash_fixture_has_unmatched_begin_and_torn_line(self):
        p = validate(fixture_lines("log_crash.jsonl"))
        self.assertTrue(any("without txn.end" in x for x in p))
        self.assertTrue(any("invalid JSON" in x for x in p))
        self.assertEqual(
            [x for x in p if "invalid JSON" not in x and "without txn.end" not in x], [])

    def test_crash_fixture_allowed_when_declared(self):
        p = validate(fixture_lines("log_crash.jsonl"), allow_unmatched_begin=True)
        self.assertEqual(p, ["line 2: invalid JSON"])

    def test_non_increasing_seq_detected(self):
        self.assertTrue(any("seq" in x for x in validate(fixture_lines("log_bad_seq.jsonl"))))

    def test_url_credentials_detected(self):
        self.assertTrue(any("credentials" in x for x in validate(fixture_lines("log_bad_creds.jsonl"))))


class AxlogToolTests(unittest.TestCase):
    """Tests of axlog.py as reconciled with LOGGING.md draft 1 (W12 424e210d)."""

    def setUp(self):
        cache = os.path.expanduser(os.environ.get("AX_TEST_TMP", "~/.cache/axiovarn/ax-tests"))
        os.makedirs(cache, exist_ok=True)
        self._tmp = tempfile.TemporaryDirectory(dir=cache)
        self.addCleanup(self._tmp.cleanup)
        self.path = os.path.join(self._tmp.name, "ax.jsonl")

    def lines(self):
        with open(self.path, encoding="utf-8") as f:
            return [l for l in f.read().split("\n") if l]

    def recs(self):
        return [json.loads(l) for l in self.lines()]

    def cli(self, *args):
        return subprocess.run([sys.executable, "-I", AXLOG] + list(args),
                               capture_output=True, text=True, timeout=30)

    # ---- writer ----
    def test_full_transaction_passes_checklist(self):
        with axlog.LogWriter(self.path) as w:
            tid = w.begin("install", ["foo"], cmdline="ax install foo")
            w.phase("verify")
            w.log("pkg.verify", pkg="foo", ver="1.0-1", ok=True, trust="signed", key="K")
            w.commit(files=3)
            w.end("ok")
        self.assertRegex(tid, TXN_RE)
        self.assertEqual(validate(self.lines()), [])
        rs = self.recs()
        self.assertEqual([r["seq"] for r in rs], [1, 2, 3, 4, 5])
        self.assertEqual([r["event"] for r in rs],
                         ["txn.begin", "txn.phase", "pkg.verify", "txn.commit", "txn.end"])
        self.assertEqual(rs[-1]["result"], "ok")
        self.assertEqual(rs[0]["op"], "install")
        self.assertTrue(all(r["txn"] == tid and r["v"] == 1 for r in rs))
        self.assertEqual(axlog.validate_file(self.path), [])

    def test_ts_millisecond_utc_and_flat_extras(self):
        with axlog.LogWriter(self.path) as w:
            w.log("repo.sync", repo="core", result="ok", bytes=12)
        r = self.recs()[0]
        self.assertRegex(r["ts"], TS_RE)
        self.assertEqual((r["repo"], r["result"], r["bytes"]), ("core", "ok", 12))
        self.assertNotIn("data", r)

    def test_txn_optional(self):
        with axlog.LogWriter(self.path) as w:
            w.log("repo.sync")
        self.assertNotIn("txn", self.recs()[0])
        self.assertEqual(len(list(axlog.read_log(self.path))), 1)

    def test_new_txn_ids_unique_and_formatted(self):
        ids = {axlog.new_txn_id() for _ in range(50)}
        self.assertEqual(len(ids), 50)
        for i in ids:
            self.assertRegex(i, TXN_RE)

    def test_bad_inputs_rejected_and_nothing_written(self):
        with axlog.LogWriter(self.path) as w:
            with self.assertRaises(ValueError):
                w.log("x", level="fatal")
            with self.assertRaises(ValueError):
                w.log("")
            with self.assertRaises(ValueError):
                w.phase("bogus")
        self.assertEqual(self.lines(), [])

    def test_log_after_close_raises(self):
        w = axlog.LogWriter(self.path)
        w.close()
        with self.assertRaises(ValueError):
            w.log("x")

    def test_second_writer_appends_and_seq_continues(self):
        with axlog.LogWriter(self.path) as w:
            w.log("a")
        with axlog.LogWriter(self.path) as w:
            w.log("b")
        self.assertEqual([r["seq"] for r in self.recs()], [1, 2])

    def test_url_credentials_are_stripped(self):
        with axlog.LogWriter(self.path) as w:
            w.log("pkg.download", url="https://bob:hunter2@example.invalid/a.ax",
                  msg="fetch https://bob:hunter2@example.invalid/a.ax")
        raw = "\n".join(self.lines())
        self.assertNotIn("hunter2", raw)
        self.assertNotIn("bob:", raw)
        self.assertIn("example.invalid", raw)

    def test_line_under_4kib_and_still_valid_json(self):
        with axlog.LogWriter(self.path) as w:
            w.log("txn.begin", msg="y" * 10000)
            w.end("failed", error={"code": "E_INTERNAL", "msg": "m", "detail": "d" * 10000})
        for l in self.lines():
            self.assertLess(len(l.encode("utf-8")), 4096)
            json.loads(l)

    def test_concurrent_writers_never_interleave(self):
        n_threads, per = 8, 40
        big = "x" * 3000

        def work(i):
            with axlog.LogWriter(self.path) as w:
                for _ in range(per):
                    w.log("c", msg=big, pkg="p%d" % i)

        ts = [threading.Thread(target=work, args=(i,)) for i in range(n_threads)]
        for t in ts:
            t.start()
        for t in ts:
            t.join()
        rs = self.recs()  # raises if any line is torn
        self.assertEqual(len(rs), n_threads * per)
        self.assertEqual(sorted(r["seq"] for r in rs), list(range(1, n_threads * per + 1)))

    def test_torn_tail_recovery(self):
        shutil.copyfile(os.path.join(FIX, "log_crash.jsonl"), self.path)
        with axlog.LogWriter(self.path) as w:
            w.log("repo.sync")
        events = []
        for l in self.lines():
            try:
                events.append(json.loads(l)["event"])
            except ValueError:
                events.append("<torn>")
        self.assertEqual(events[0], "txn.begin")
        self.assertIn("<torn>", events)  # fragment is kept, not rewritten
        self.assertIn("log.recover", events)
        rec = [r for r in self.recs_skip() if r["event"] == "log.recover"][0]
        self.assertGreater(rec["dropped_bytes"], 0)
        self.assertEqual(events[-1], "repo.sync")

    def recs_skip(self):
        return list(axlog.read_log(self.path))

    def test_rotation(self):
        with axlog.LogWriter(self.path, max_bytes=2000, keep=3) as w:
            for i in range(40):
                w.log("repo.sync", msg="m" * 100)
        d = os.path.dirname(self.path)
        names = sorted(os.listdir(d))
        self.assertIn("ax.jsonl.1", names)
        self.assertLessEqual(len([n for n in names if n.startswith("ax.jsonl.")]), 3)
        first = self.recs()[0]
        self.assertEqual(first["event"], "log.rotate")
        self.assertEqual(first["seq"], 1)  # seq resets per file
        self.assertIn("previous", first)

    def test_no_rotation_mid_transaction(self):
        with axlog.LogWriter(self.path, max_bytes=500) as w:
            w.begin("install", ["a"])
            for _ in range(20):
                w.log("txn.phase", phase="stage", msg="z" * 100)
            self.assertFalse(os.path.exists(self.path + ".1"))
            w.end("ok")

    # ---- reader ----
    def test_reader_skips_torn_final_line_and_counts_it(self):
        stats = {}
        recs = list(axlog.read_log(os.path.join(FIX, "log_crash.jsonl"), stats))
        self.assertEqual(len(recs), 1)
        self.assertEqual(stats["skipped"], 1)

    def test_reader_strict_raises(self):
        with self.assertRaises(ValueError):
            list(axlog.read_log(os.path.join(FIX, "log_crash.jsonl"), strict=True))

    def test_reader_passes_unknown_events_and_fields(self):
        recs = list(axlog.read_log(os.path.join(FIX, "log_good.jsonl")))
        self.assertEqual(len(recs), 7)
        self.assertIn("future.event", [r["event"] for r in recs])

    def test_filters(self):
        recs = [
            {"txn": "t1", "event": "a", "level": "info", "pkg": "x", "ts": "2026-11-28T08:00:00.000Z"},
            {"txn": "t1", "event": "b", "level": "error", "pkg": "y", "ts": "2026-11-28T09:00:00.000Z"},
            {"txn": "t2", "event": "a", "level": "warn", "pkg": "x", "ts": "2026-11-28T10:00:00.000Z"},
        ]
        f = lambda **k: [(r["txn"], r["event"]) for r in axlog.filter_records(recs, **k)]
        self.assertEqual(f(txn="t1"), [("t1", "a"), ("t1", "b")])
        self.assertEqual(f(pkg="x"), [("t1", "a"), ("t2", "a")])
        self.assertEqual(f(event="b"), [("t1", "b")])
        self.assertEqual(f(level="warn"), [("t1", "b"), ("t2", "a")])
        self.assertEqual(f(since="2026-11-28T09:00:00.000Z"), [("t1", "b"), ("t2", "a")])
        self.assertEqual(f(until="2026-11-28T09:00:00.000Z"), [("t1", "a"), ("t1", "b")])

    def test_transactions_summary_results(self):
        txns = axlog.transactions(axlog.read_log(os.path.join(FIX, "log_good.jsonl")))
        self.assertEqual([t["result"] for t in txns], ["ok", "failed"])
        self.assertEqual(txns[0]["op"], "upgrade")
        self.assertEqual(txns[1]["targets"], ["zlib"])

    def test_transactions_crash_is_incomplete(self):
        txns = axlog.transactions(axlog.read_log(os.path.join(FIX, "log_crash.jsonl")))
        self.assertEqual([t["result"] for t in txns], ["incomplete"])

    # ---- LOGGING.md draft 2 ----
    def test_known_events_match_spec_table(self):
        with open(os.path.join(ROOT, "docs", "ax", "LOGGING.md"), encoding="utf-8") as f:
            spec = f.read()
        sec = spec.split("### Events", 1)[1].split("### Error object", 1)[0]
        in_spec = set()
        for row in sec.splitlines():
            if row.startswith("|") and not row.startswith("|---"):
                in_spec.update(re.findall(r"`([a-z]+(?:\.[a-z_]+)+)`", row.split("|")[1]))
        in_spec.discard("")
        self.assertTrue(in_spec)
        self.assertEqual(set(axlog.KNOWN_EVENTS), in_spec)

    def test_ops_and_phases_match_spec(self):
        self.assertEqual(set(axlog.OPS), {"install", "remove", "upgrade", "rollback", "snapshot", "prune"})
        self.assertIn("plan", axlog.PHASES)
        with axlog.LogWriter(self.path) as w:
            w.begin("prune")
            for ph in axlog.PHASES:
                w.phase(ph)
            w.end("ok")
        self.assertEqual(validate(self.lines()), [])

    def test_every_known_event_and_unknown_events_validate(self):
        with axlog.LogWriter(self.path) as w:
            for ev in sorted(axlog.KNOWN_EVENTS) + ["future.thing"]:
                w.log(ev, pkg="p")
        self.assertEqual(axlog.validate_file(self.path), [])
        self.assertEqual(len(self.recs()), len(axlog.KNOWN_EVENTS) + 1)

    def test_draft2_config_and_service_fields_pass_through(self):
        with axlog.LogWriter(self.path) as w:
            w.log("config.replace", level="warn", pkg="p", path="/etc/x", interactive=True,
                  old_pristine="a" * 64, new_pristine="b" * 64, live="c" * 64, saved="/etc/x.axsave")
            w.log("service.restart", unit="foo.service", action="defer", result="deferred", policy="ask")
        r = self.recs()
        self.assertEqual(r[0]["saved"], "/etc/x.axsave")
        self.assertEqual((r[1]["action"], r[1]["policy"]), ("defer", "ask"))

    # ---- snapshot manifest fields (LOGGING.md draft 5) ----
    def test_manifest_fields_valid_only_on_their_events(self):
        base = {"v": 1, "ts": "2026-11-28T08:00:00.000Z", "seq": 1, "level": "info"}
        h = "a" * 64
        ok = [
            dict(base, event="txn.end", result="ok", snapshot="S", snapshot_manifest_sha256=h),
            dict(base, event="txn.end", result="ok"),
            dict(base, event="snapshot.create", snapshot="S", manifest_sha256=h),
            dict(base, event="snapshot.restore", snapshot="S", manifest_sha256=h, manifest_ok=True),
            dict(base, event="snapshot.restore", snapshot="S", manifest_sha256=h, manifest_ok=False),
        ]
        for r in ok:
            self.assertEqual(axlog.validate_record(r), [], r)
        bad = [
            dict(base, event="snapshot.create", snapshot_manifest_sha256=h),
            dict(base, event="txn.begin", manifest_sha256=h),
            dict(base, event="snapshot.create", manifest_ok=True),
            dict(base, event="txn.end", manifest_sha256=h),
            dict(base, event="txn.end", snapshot="S"),                       # snapshot without hash
            dict(base, event="txn.end", snapshot_manifest_sha256=h),         # hash without snapshot
            dict(base, event="txn.end", snapshot="S", snapshot_manifest_sha256="A" * 64),  # uppercase
            dict(base, event="snapshot.create", manifest_sha256="a" * 63),
            dict(base, event="snapshot.restore", manifest_sha256=h, manifest_ok="yes"),
            dict(base, event="snapshot.restore", manifest_sha256=h, manifest_ok=1),
        ]
        for r in bad:
            self.assertTrue(axlog.validate_record(r), r)

    def test_restore_with_failed_manifest_check_defaults_to_warn(self):
        h = "b" * 64
        with axlog.LogWriter(self.path) as w:
            w.log("snapshot.restore", snapshot="S", manifest_sha256=h, manifest_ok=False)
            w.log("snapshot.restore", snapshot="S", manifest_sha256=h, manifest_ok=True)
            w.log("snapshot.restore", level="error", snapshot="S", manifest_sha256=h, manifest_ok=False)
            w.log("repo.sync")
        self.assertEqual([r["level"] for r in self.recs()], ["warn", "info", "error", "info"])
        self.assertEqual(axlog.validate_file(self.path), [])

    # ---- validators ----
    def test_validate_file_flags_bad_fixtures(self):
        self.assertEqual(axlog.validate_file(os.path.join(FIX, "log_good.jsonl")), [])
        self.assertTrue(any("seq" in p for p in axlog.validate_file(os.path.join(FIX, "log_bad_seq.jsonl"))))
        self.assertTrue(any("credentials" in p for p in axlog.validate_file(os.path.join(FIX, "log_bad_creds.jsonl"))))
        self.assertTrue(any("unparseable" in p for p in axlog.validate_file(os.path.join(FIX, "log_crash.jsonl"))))

    def test_validate_record(self):
        ok = {"v": 1, "ts": "2026-11-28T08:00:00.000Z", "seq": 1, "event": "e", "level": "info"}
        self.assertEqual(axlog.validate_record(ok), [])
        self.assertTrue(axlog.validate_record({k: v for k, v in ok.items() if k != "seq"}))
        self.assertTrue(axlog.validate_record(dict(ok, ts="2026-11-28T08:00:00Z")))
        self.assertTrue(axlog.validate_record(dict(ok, level="fatal")))
        self.assertTrue(axlog.validate_record(dict(ok, seq=True)))

    # ---- CLI ----
    def test_cli_summary_newest_first(self):
        r = self.cli("--log", os.path.join(FIX, "log_good.jsonl"))
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout.strip().splitlines()
        self.assertEqual(len(out), 2)
        self.assertIn("zlib", out[0])
        self.assertIn("openssl", out[1])

    def test_cli_raw_json_and_skip_notice(self):
        r = self.cli("--log", os.path.join(FIX, "log_crash.jsonl"), "--raw", "--json")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(len(r.stdout.strip().splitlines()), 1)
        json.loads(r.stdout.strip())
        self.assertIn("skipped 1", r.stderr)

    def test_cli_level_and_time_filters(self):
        g = os.path.join(FIX, "log_good.jsonl")
        r = self.cli("--log", g, "--raw", "--json", "--level", "error")
        self.assertEqual(len(r.stdout.strip().splitlines()), 2)
        r = self.cli("--log", g, "--raw", "--json", "--since", "2026-11-28T09:00:00.000Z")
        self.assertEqual(len(r.stdout.strip().splitlines()), 3)

    def test_cli_check_exit_codes(self):
        self.assertEqual(self.cli("--log", os.path.join(FIX, "log_good.jsonl"), "--check").returncode, 0)
        self.assertEqual(self.cli("--log", os.path.join(FIX, "log_bad_seq.jsonl"), "--check").returncode, 1)

    def test_cli_requires_log_file(self):
        env = {k: v for k, v in os.environ.items() if k != "AX_LOG"}
        r = subprocess.run([sys.executable, "-I", AXLOG], capture_output=True, text=True, timeout=30, env=env)
        self.assertNotEqual(r.returncode, 0)


if __name__ == "__main__":
    unittest.main()
