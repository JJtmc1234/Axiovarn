# SPDX-License-Identifier: MIT
"""T039: every `ax` client run writes a valid JSONL log (docs/ax/LOGGING.md, schema v1).

Spec-first. The client (tools/ax/axclient.py, W06) has not landed when this is
written, so the module skips until it does. The command line shape is isolated in
`Client` below so a different spelling is a one-place change:

    axclient.py --root ROOT init
    axclient.py --root ROOT [--repo DIR] [--keyring DIR] install NAME[=VER]...
    axclient.py --root ROOT remove NAME...
    axclient.py --root ROOT verify | list
Exit codes: 0 ok, 1 failure, 2 usage, 3 lock, 4 trust/verify, 5 sandbox.

Log under test: ROOT/var/log/ax/ax.jsonl (DESIGN.md 5.2), validated with axlog.
Packages are real (axpkg build), the repo is a real local repo (axrepo index).
Everything lives under ~/.cache/axiovarn/ax-tests and the client only ever gets a
scratch --root. No keys are generated; where trust is needed the client's own
test-only switch is used (see TRUST_ENV).
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import unittest

import axtest

# Contract (agents/L12/T039-PLAN.md): the stub verifier fails closed, host openssl needs this.
# Success paths sign the test repo with a throwaway key made here (never committed).
TRUST_ENV = {"AX_ALLOW_HOST_OPENSSL": "1", "AX_VERIFY_BACKEND": "openssl"}
SECRET = "hunter2-s3cr3t"
GEN = "2026-11-28T12:00:00Z"

axlog = None


def setUpModule():
    global axlog
    axlog = axtest.load_tool("axlog")
    axtest.load_tool("axmeta")
    axtest.load_tool("axpkg")
    axtest.load_tool("axrepo")
    axtest.load_tool("axclient")


def info(name, version):
    return ("Name: %s\nVersion: %s\nArch: x86_64\nSummary: test package %s\nLicense: MIT\n"
            "Maintainer: Package Team <packages@example.invalid>\n" % (name, version, name))


class Client(unittest.TestCase):
    def setUp(self):
        self.tmp = axtest.mkdtemp("axclient-log-")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.root = os.path.join(self.tmp, "root")
        self.base = os.path.join(self.tmp, "repo")  # --repo takes the base: <channel>/<repo>/<arch>/ below it
        self.repo = os.path.join(self.base, "stable", "core", "x86_64")
        os.makedirs(self.root)
        os.makedirs(self.repo)
        self.n = 0

    # --- adapter: the only place that knows the CLI spelling ---------------
    def tool(self, script, *argv, env=None):
        e = dict(os.environ, SOURCE_DATE_EPOCH="1764331200", **TRUST_ENV)
        e.update(env or {})
        return subprocess.run([sys.executable, "-I", os.path.join(axtest.TOOLS, script), *argv],
                              env=e, capture_output=True, text=True, timeout=120)

    def ax(self, *argv, repo=True, env=None):
        pre = ["--root", self.root]
        if repo:
            pre += ["--repo", self.base]  # global flags go before the command (L12)
        return self.tool("axclient.py", *pre, *argv, env=env)

    @property
    def logpath(self):
        return os.path.join(self.root, "var", "log", "ax", "ax.jsonl")

    # --- fixtures ----------------------------------------------------------
    def pkg(self, name, version):
        self.n += 1
        src = os.path.join(self.tmp, "src%d" % self.n)
        os.makedirs(os.path.join(src, "root", "usr", "share"))
        with open(os.path.join(src, "AXINFO"), "w") as f:
            f.write(info(name, version))
        with open(os.path.join(src, "root", "usr", "share", name), "w") as f:
            f.write("payload of %s\n" % name)
        r = self.tool("axpkg.py", "build", src, "-o", self.repo)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout.strip()

    def index(self):
        r = self.tool("axrepo.py", "index", self.repo, "--generated", GEN)
        self.assertEqual(r.returncode, 0, r.stderr)

    def sign_and_trust(self):
        if not shutil.which("openssl"):
            self.skipTest("openssl not installed")
        key = os.path.join(self.tmp, "k.pem")
        pub = os.path.join(self.tmp, "k.pub.pem")
        subprocess.run(["openssl", "genpkey", "-algorithm", "ed25519", "-out", key],
                       check=True, capture_output=True)
        subprocess.run(["openssl", "pkey", "-in", key, "-pubout", "-out", pub],
                       check=True, capture_output=True)
        r = self.tool("axrepo.py", "sign", self.repo, "--key", key)
        self.assertEqual(r.returncode, 0, r.stderr)
        signer = None
        with open(os.path.join(self.repo, "INDEX.sig"), encoding="utf-8") as f:
            for l in f:
                if l.startswith("signer: "):
                    signer = l[8:].strip()
        self.assertTrue(signer)
        kr = os.path.join(self.root, "etc", "ax", "keys")  # contract default keyring
        os.makedirs(os.path.join(kr, "trusted"))
        os.makedirs(os.path.join(kr, "revoked"))
        shutil.copy(pub, os.path.join(kr, "trusted", signer + ".pub"))

    def setup_root(self, *pkgs, signed=True):
        for n, v in pkgs:
            self.pkg(n, v)
        self.index()
        r = self.ax("init", repo=False)
        self.assertEqual(r.returncode, 0, "init failed: " + r.stderr)
        if signed:
            self.sign_and_trust()

    # --- log helpers -------------------------------------------------------
    def records(self):
        self.assertTrue(os.path.exists(self.logpath), "no log at %s" % self.logpath)
        stats = {}
        recs = list(axlog.read_log(self.logpath, stats=stats))
        self.assertEqual(stats.get("skipped", 0), 0, "log has unparseable lines")
        return recs

    def assert_valid(self):
        self.assertEqual(axlog.validate_file(self.logpath), [])
        with open(self.logpath, "rb") as f:
            raw = f.read()
        self.assertTrue(raw.endswith(b"\n"), "log must end with a newline")
        for line in raw.split(b"\n")[:-1]:
            self.assertLess(len(line), 4096)
            self.assertIsInstance(json.loads(line), dict)

    def txns(self):
        """Group records by txn id, in log order."""
        out = {}
        for r in self.records():
            if "txn" in r:
                out.setdefault(r["txn"], []).append(r)
        return out

    def last_txn(self):
        t = self.txns()
        self.assertTrue(t, "no transaction in log")
        return list(t.values())[-1]


class SuccessLogTests(Client):
    def test_install_writes_valid_complete_transaction(self):
        self.setup_root(("alpha", "1.0-1"))
        r = self.ax("install", "alpha")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assert_valid()
        t = self.last_txn()
        ev = [x["event"] for x in t]
        self.assertEqual(ev[0], "txn.begin")
        self.assertEqual(ev[-1], "txn.end")
        self.assertEqual(ev.count("txn.begin"), 1)
        self.assertEqual(ev.count("txn.end"), 1)
        self.assertEqual(t[0]["op"], "install")
        self.assertIn("alpha", " ".join(t[0]["targets"]))
        self.assertEqual(t[-1]["result"], "ok")
        self.assertNotIn("error", t[-1])
        self.assertIsInstance(t[-1]["duration_ms"], int)
        for e in ("pkg.verify", "pkg.install", "txn.commit"):
            self.assertIn(e, ev)
        self.assertLess(ev.index("pkg.verify"), ev.index("txn.commit"), "verify must precede commit")
        v = [x for x in t if x["event"] == "pkg.verify"][0]
        self.assertIs(v["ok"], True)
        self.assertEqual((v["pkg"], v["ver"]), ("alpha", "1.0-1"))

    def test_remove_writes_valid_complete_transaction(self):
        self.setup_root(("alpha", "1.0-1"))
        self.assertEqual(self.ax("install", "alpha").returncode, 0)
        r = self.ax("remove", "alpha", repo=False)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assert_valid()
        t = self.last_txn()
        self.assertEqual(t[0]["op"], "remove")
        self.assertEqual(t[-1]["event"], "txn.end")
        self.assertEqual(t[-1]["result"], "ok")
        self.assertIn("pkg.remove", [x["event"] for x in t])

    def test_every_begin_has_one_end_and_txn_ids_are_unique_and_formed(self):
        self.setup_root(("alpha", "1.0-1"), ("bravo", "2.0-1"))
        self.assertEqual(self.ax("install", "alpha").returncode, 0)
        self.assertEqual(self.ax("install", "bravo").returncode, 0)
        self.assertEqual(self.ax("remove", "alpha", repo=False).returncode, 0)
        self.assert_valid()
        recs = self.records()
        begins = [r["txn"] for r in recs if r["event"] == "txn.begin"]
        ends = [r["txn"] for r in recs if r["event"] == "txn.end"]
        self.assertEqual(len(begins), len(set(begins)), "txn ids must be unique")
        self.assertEqual(sorted(begins), sorted(ends))
        for t in begins:
            self.assertRegex(t, r"^\d{8}T\d{6}Z-[0-9a-f]{6}$")

    def test_log_is_append_only_across_runs(self):
        self.setup_root(("alpha", "1.0-1"), ("bravo", "2.0-1"))
        self.assertEqual(self.ax("install", "alpha").returncode, 0)
        with open(self.logpath, "rb") as f:
            before = f.read()
        self.assertEqual(self.ax("install", "bravo").returncode, 0)
        with open(self.logpath, "rb") as f:
            after = f.read()
        self.assertTrue(after.startswith(before), "earlier log lines were rewritten")
        self.assertGreater(len(after), len(before))
        self.assert_valid()

    def test_log_stays_inside_the_scratch_root(self):
        """The client must not write the host's real log (DESIGN.md 5.2)."""
        self.setup_root(("alpha", "1.0-1"))
        home_log = os.path.expanduser("~/.local/state/ax/ax.jsonl")
        before = os.stat(home_log).st_mtime_ns if os.path.exists(home_log) else None
        self.assertEqual(self.ax("install", "alpha").returncode, 0)
        after = os.stat(home_log).st_mtime_ns if os.path.exists(home_log) else None
        self.assertEqual(before, after, "client wrote the host user log despite --root")

    def test_dry_run_logs_begin_dry_run_true_and_end_ok_without_snapshot(self):
        self.setup_root(("alpha", "1.0-1"))
        r = self.ax("--dry-run", "install", "alpha")  # global flag, before the command
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse(os.path.exists(os.path.join(self.root, "usr", "share", "alpha")))
        self.assert_valid()
        t = self.last_txn()
        self.assertEqual(t[0]["event"], "txn.begin")
        self.assertIs(t[0]["dry_run"], True)
        self.assertEqual(t[0]["op"], "install")
        end = t[-1]
        self.assertEqual(end["event"], "txn.end")
        self.assertEqual(end["result"], "ok")
        self.assertNotIn("error", end)
        self.assertNotIn("snapshot", end)
        self.assertNotIn("snapshot_manifest_sha256", end)
        ev = [x["event"] for x in t]
        for e in ("pkg.install", "txn.commit", "snapshot.create", "pkg.remove"):
            self.assertNotIn(e, ev, "dry run must not log %s" % e)
        self.assertFalse(os.path.exists(os.path.join(self.root, "var", "lib", "ax", "snapshots"))
                         and os.listdir(os.path.join(self.root, "var", "lib", "ax", "snapshots")),
                         "dry run left a snapshot on disk")


class ErrorLogTests(Client):
    def end_error(self, t):
        end = t[-1]
        self.assertEqual(end["event"], "txn.end")
        self.assertIn(end["result"], ("failed", "rolled_back", "aborted"))
        self.assertEqual(end["level"], "error")
        err = end["error"]
        self.assertIn(err["code"], axlog.ERROR_CODES)
        self.assertTrue(err["msg"])
        return err

    def test_unknown_package_fails_with_E_RESOLVE(self):
        self.setup_root(("alpha", "1.0-1"))
        r = self.ax("install", "nosuchpkg")
        self.assertEqual(r.returncode, 1)
        self.assert_valid()
        err = self.end_error(self.last_txn())
        self.assertEqual(err["code"], "E_RESOLVE")
        self.assertEqual(err.get("reason", "unsat"), "unsat")

    def test_tampered_archive_fails_with_E_VERIFY_and_installs_nothing(self):
        self.setup_root(("alpha", "1.0-1"))
        arc = [f for f in os.listdir(self.repo) if f.endswith(".axpkg")][0]
        p = os.path.join(self.repo, arc)
        with open(p, "r+b") as f:
            f.seek(-8, os.SEEK_END)
            b = f.read(1)
            f.seek(-8, os.SEEK_END)
            f.write(bytes([b[0] ^ 0xFF]))
        r = self.ax("install", "alpha")
        self.assertEqual(r.returncode, 4, "trust/verify failure is exit 4 (contract)")
        self.assertFalse(os.path.exists(os.path.join(self.root, "usr", "share", "alpha")))
        self.assert_valid()
        t = self.last_txn()
        err = self.end_error(t)
        self.assertIn(err["code"], ("E_VERIFY", "E_TRUST"))
        bad = [x for x in t if x["event"] == "pkg.verify"]
        self.assertTrue(bad, "failed verification must be logged as pkg.verify")
        self.assertIs(bad[-1]["ok"], False)
        self.assertTrue(bad[-1].get("reason"))
        self.assertNotIn("txn.commit", [x["event"] for x in t])
        self.assertNotIn("pkg.install", [x["event"] for x in t])

    def test_unsigned_repo_fails_closed_and_is_logged(self):
        self.setup_root(("alpha", "1.0-1"), signed=False)
        r = self.ax("install", "alpha")
        self.assertEqual(r.returncode, 4, "unsigned repo must fail closed with exit 4")
        self.assertFalse(os.path.exists(os.path.join(self.root, "usr", "share", "alpha")))
        self.assert_valid()
        err = self.end_error(self.last_txn())
        self.assertIn(err["code"], ("E_VERIFY", "E_TRUST"))

    def test_usage_error_exit_2_does_not_leave_a_dangling_transaction(self):
        self.setup_root(("alpha", "1.0-1"))
        r = self.ax("install", "--no-such-flag", "alpha")
        self.assertEqual(r.returncode, 2)
        if os.path.exists(self.logpath):
            self.assert_valid()
            recs = self.records()
            b = sum(1 for x in recs if x["event"] == "txn.begin")
            e = sum(1 for x in recs if x["event"] == "txn.end")
            self.assertEqual(b, e, "usage error left a txn.begin without txn.end")

    def test_failed_run_never_loses_the_log_line_of_begin(self):
        """txn.begin is fsynced before work starts, so it exists even on failure."""
        self.setup_root(("alpha", "1.0-1"))
        self.ax("install", "nosuchpkg")
        t = self.last_txn()
        self.assertEqual(t[0]["event"], "txn.begin")
        self.assertEqual(t[0]["op"], "install")


class SnapshotHashTests(Client):
    def snapshot_end(self):
        t = self.last_txn()
        end = t[-1]
        self.assertEqual(end["event"], "txn.end")
        return t, end

    def test_snapshot_manifest_hash_matches_file_on_disk(self):
        self.setup_root(("alpha", "1.0-1"), ("alpha", "2.0-1"))
        self.assertEqual(self.ax("install", "alpha=1.0-1").returncode, 0)
        r = self.ax("install", "alpha=2.0-1")  # upgrade replaces files, so a snapshot is made
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assert_valid()
        t, end = self.snapshot_end()
        if "snapshot" not in end:
            self.skipTest("client made no snapshot for this transaction (policy off)")
        self.assertIn("snapshot_manifest_sha256", end, "snapshot and its hash appear together")
        self.assertEqual(end["snapshot"], end["txn"], "transaction snapshot id equals txn id")
        self.assertRegex(end["snapshot_manifest_sha256"], r"^[0-9a-f]{64}$")
        mpath = os.path.join(self.root, "var", "lib", "ax", "snapshots", end["snapshot"], "manifest.json")
        with open(mpath, "rb") as f:
            self.assertEqual(hashlib.sha256(f.read()).hexdigest(), end["snapshot_manifest_sha256"])
        with open(mpath, encoding="utf-8") as f:
            json.load(f)  # manifest is JSON
        created = [x for x in t if x["event"] == "snapshot.create"]
        self.assertEqual(len(created), 1)
        self.assertEqual(created[0]["snapshot"], end["snapshot"])
        self.assertRegex(created[0]["manifest_sha256"], r"^[0-9a-f]{64}$")

    def test_no_snapshot_fields_when_no_snapshot_was_made(self):
        self.setup_root(("alpha", "1.0-1"))
        self.ax("install", "nosuchpkg")  # fails before any snapshot
        _, end = self.snapshot_end()
        self.assertNotIn("snapshot", end)
        self.assertNotIn("snapshot_manifest_sha256", end)

    def test_snapshot_hash_catches_manifest_tampering(self):
        self.setup_root(("alpha", "1.0-1"), ("alpha", "2.0-1"))
        self.assertEqual(self.ax("install", "alpha=1.0-1").returncode, 0)
        self.assertEqual(self.ax("install", "alpha=2.0-1").returncode, 0)
        _, end = self.snapshot_end()
        if "snapshot" not in end:
            self.skipTest("client made no snapshot for this transaction (policy off)")
        mpath = os.path.join(self.root, "var", "lib", "ax", "snapshots", end["snapshot"], "manifest.json")
        with open(mpath, "ab") as f:
            f.write(b" ")
        with open(mpath, "rb") as f:
            self.assertNotEqual(hashlib.sha256(f.read()).hexdigest(), end["snapshot_manifest_sha256"])


class SecretHygieneTests(Client):
    CRED = re.compile(r"://[^/\s:@]+:[^/\s@]*@")

    def all_log_text(self):
        d = os.path.dirname(self.logpath)
        out = ""
        for f in sorted(os.listdir(d)):
            with open(os.path.join(d, f), encoding="utf-8", errors="replace") as fh:
                out += fh.read()
        return out

    def test_url_credentials_never_reach_the_log(self):
        self.setup_root(("alpha", "1.0-1"))
        url = "file://tester:%s@localhost%s" % (SECRET, self.base)
        # outcome (works or refuses) is not the point; what lands in the log is
        self.tool("axclient.py", "--root", self.root, "--repo", url, "install", "alpha")
        if os.path.exists(self.logpath):
            text = self.all_log_text()
            self.assertNotIn(SECRET, text)
            self.assertIsNone(self.CRED.search(text))
            self.assert_valid()

    def test_no_private_key_material_in_log(self):
        self.setup_root(("alpha", "1.0-1"))
        self.ax("install", "alpha")
        self.ax("install", "nosuchpkg")
        text = self.all_log_text()
        for needle in ("PRIVATE KEY", "BEGIN OPENSSH", "BEGIN PGP"):
            self.assertNotIn(needle, text)

    def test_environment_secrets_are_not_logged(self):
        self.setup_root(("alpha", "1.0-1"))
        env = {"AX_TEST_TOKEN": SECRET, "HTTP_PROXY": "http://u:%s@proxy.invalid:3128" % SECRET}
        self.ax("install", "alpha", env=env)
        self.ax("install", "nosuchpkg", env=env)
        self.assertNotIn(SECRET, self.all_log_text())

    def test_cmdline_field_has_arguments_only_and_no_credentials(self):
        self.setup_root(("alpha", "1.0-1"))
        self.ax("install", "alpha")
        begin = self.last_txn()[0]
        cmd = begin.get("cmdline", "")
        self.assertIsNone(self.CRED.search(cmd))
        self.assertLessEqual(len(cmd), 4096)

    def test_no_telemetry_fields(self):
        """LOGGING.md: local only. The log carries no machine identifiers beyond user/pid."""
        self.setup_root(("alpha", "1.0-1"))
        self.ax("install", "alpha")
        for rec in self.records():
            for k in rec:
                self.assertNotIn(k.lower(), ("hostname", "machine_id", "mac", "serial", "ip", "token", "password"),
                                 "suspicious field %r in %s" % (k, rec["event"]))


class ReadOnlyCommandTests(Client):
    def test_verify_and_list_keep_log_valid(self):
        self.setup_root(("alpha", "1.0-1"))
        self.assertEqual(self.ax("install", "alpha").returncode, 0)
        for cmd in ("verify", "list"):
            r = self.ax(cmd, repo=False)
            self.assertEqual(r.returncode, 0, "%s: %s" % (cmd, r.stderr))
            self.assert_valid()
        recs = self.records()
        b = sum(1 for x in recs if x["event"] == "txn.begin")
        e = sum(1 for x in recs if x["event"] == "txn.end")
        self.assertEqual(b, e)


if __name__ == "__main__":
    unittest.main()
