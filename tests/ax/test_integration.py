# SPDX-License-Identifier: MIT
"""End-to-end host test of the ax tools working together (W12).

axpkg build -> axrepo index/sign/verify -> axresolve -> axlog transaction.
Uses the real tool CLIs via subprocess. All files live in a mkdtemp dir under
~/.cache/axiovarn/ax-tests (override with AX_TEST_TMP); nothing touches system paths.
Skipped when openssl is missing. A failure here is attributed in its message
to the tool whose behaviour is wrong (owner in brackets).
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

import axtest

OWNERS = {"axpkg": "W10", "axrepo": "W11", "axresolve": "W08", "axlog": "W12", "axmeta": "W09"}
INFO = ("Name: %s\nVersion: %s\nArch: x86_64\nSummary: test package %s\n"
        "License: MIT\nMaintainer: Test <t@example.invalid>\n")
HAVE_OPENSSL = shutil.which("openssl") is not None


def _tmp_root():
    base = os.environ.get("AX_TEST_TMP") or os.path.expanduser("~/.cache/axiovarn/ax-tests")
    os.makedirs(base, exist_ok=True)
    return base


def run_tool(tool, *argv):
    script = os.path.join(axtest.TOOLS, tool + ".py")
    env = dict(os.environ, SOURCE_DATE_EPOCH="1700000000")
    return subprocess.run([sys.executable, "-I", script, *argv], env=env,
                          capture_output=True, text=True, timeout=120)


@unittest.skipUnless(HAVE_OPENSSL, "openssl not installed")
class Integration(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        for t in ("axpkg", "axrepo", "axresolve", "axlog"):
            axtest.load_tool(t)  # SkipTest if absent
        cls.axlog = axtest.load_tool("axlog")

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="axint-", dir=_tmp_root())
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.repo = os.path.join(self.tmp, "stable", "core", "x86_64")
        os.makedirs(self.repo)
        self.key = self.genkey("good")
        self.build_pkg("libgreet", "1.0-1", [], config=True)
        self.build_pkg("greeter", "2.0-1", ["libgreet >= 1.0"])
        self.build_pkg("extra", "0.1-1", ["libgreet >= 9.0"])  # unsatisfiable
        self.ok("axrepo", "index", self.repo)
        self.ok("axrepo", "sign", self.repo, "--key", self.key)
        self.pub = self.key[:-4] + ".pub.pem"

    # ---- helpers
    def blame(self, tool, msg):
        raise self.failureException(f"[{tool}, owner {OWNERS[tool]}] {msg}")

    def ok(self, tool, *argv):
        r = run_tool(tool, *argv)
        if r.returncode != 0:
            self.blame(tool, f"{' '.join(argv)} exit {r.returncode}: {r.stdout}{r.stderr}")
        return r

    def genkey(self, name):
        priv = os.path.join(self.tmp, name + ".pem")
        subprocess.run(["openssl", "genpkey", "-algorithm", "ed25519", "-out", priv],
                       check=True, capture_output=True)
        pub = os.path.join(self.tmp, name + ".pub.pem")
        subprocess.run(["openssl", "pkey", "-in", priv, "-pubout", "-out", pub],
                       check=True, capture_output=True)
        return priv

    def build_pkg(self, name, version, deps, config=False, conflicts=(), arch="x86_64", outdir=None):
        src = os.path.join(self.tmp, "src-%s-%s" % (name, arch))
        os.makedirs(os.path.join(src, "root", "etc"))
        os.makedirs(os.path.join(src, "root", "usr", "bin"))
        text = (INFO % (name, version, name)).replace("Arch: x86_64", "Arch: " + arch)
        if deps:
            text += "Depends: %s\n" % ", ".join(deps)
        if conflicts:
            text += "Conflicts: %s\n" % ", ".join(conflicts)
        with open(os.path.join(src, "AXINFO"), "w") as f:
            f.write(text)
        with open(os.path.join(src, "root", "usr", "bin", name), "w") as f:
            f.write("#!/bin/sh\necho %s\n" % name)
        os.chmod(os.path.join(src, "root", "usr", "bin", name), 0o755)
        if config:
            with open(os.path.join(src, "root", "etc", name + ".conf"), "w") as f:
                f.write("greeting = hello\n")
            with open(os.path.join(src, "AXCONFIG"), "w") as f:
                f.write("/etc/%s.conf\n" % name)
        self.ok("axpkg", "build", src, "-o", outdir or self.repo)

    def index(self):
        return os.path.join(self.repo, "INDEX")

    def verify(self, *extra):
        return run_tool("axrepo", "verify", self.repo, *extra)

    def pkgfile(self, name):
        return next(os.path.join(self.repo, f) for f in os.listdir(self.repo)
                    if f.startswith(name + "-") and f.endswith(".axpkg"))

    # ---- positive path
    def test_full_flow(self):
        for p in ("libgreet", "greeter", "extra"):
            self.ok("axpkg", "verify", self.pkgfile(p))
        info = self.ok("axpkg", "info", self.pkgfile("libgreet")).stdout
        self.assertIn("libgreet", info)
        self.assertIn("/etc/libgreet.conf", self.ok("axpkg", "list", self.pkgfile("libgreet")).stdout)
        r = self.verify("--pubkey", self.pub, "--require-sig")
        if r.returncode != 0:
            self.blame("axrepo", "verify with correct key failed: " + r.stdout + r.stderr)
        r = self.ok("axresolve", self.index(), "greeter")
        for n in ("greeter", "libgreet"):
            if n not in r.stdout:
                self.blame("axresolve", "plan lacks %s: %s" % (n, r.stdout))
        if "extra" in r.stdout:
            self.blame("axresolve", "plan installs unrequested package: " + r.stdout)

        # extract both into a scratch root and check payload + config
        root = os.path.join(self.tmp, "root")
        for p in ("libgreet", "greeter"):
            self.ok("axpkg", "extract", self.pkgfile(p), root)
        self.assertTrue(os.path.isfile(os.path.join(root, "etc", "libgreet.conf")))
        self.assertTrue(os.access(os.path.join(root, "usr", "bin", "greeter"), os.X_OK))

        # transaction log
        log = os.path.join(self.tmp, "ax.jsonl")
        with self.axlog.LogWriter(log, fsync=False) as w:
            txn = w.begin("install", ["greeter"], "ax install greeter")
            w.phase("plan")
            w.log("pkg.verify", pkg="greeter", ver="2.0-1", ok=True, trust="strict")
            w.log("pkg.install", pkg="libgreet", ver="1.0-1", files=2)
            w.log("pkg.install", pkg="greeter", ver="2.0-1", files=1)
            w.commit(3)
            w.end("ok")
        self.assertEqual(self.axlog.validate_file(log), [])
        r = run_tool("axlog", "--log", log, "--check")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        summ = self.axlog.transactions(self.axlog.read_log(log))
        self.assertEqual([(s["txn"], s["op"], s["result"]) for s in summ], [(txn, "install", "ok")])

    # ---- negative paths
    def test_tampered_package(self):
        p = self.pkgfile("greeter")
        with open(p, "r+b") as f:
            f.seek(-8, os.SEEK_END)
            b = f.read(1)
            f.seek(-8, os.SEEK_END)
            f.write(bytes([b[0] ^ 0xFF]))
        r = self.verify("--pubkey", self.pub)
        if r.returncode == 0:
            self.blame("axrepo", "verify accepted a tampered package")
        self.assertIn("FAIL", r.stdout)
        r = run_tool("axpkg", "verify", p)
        if r.returncode == 0:
            self.blame("axpkg", "verify accepted a tampered archive")

    def test_tampered_index(self):
        with open(self.index(), "a") as f:
            f.write("\n")
        r = self.verify("--pubkey", self.pub)
        if r.returncode == 0:
            self.blame("axrepo", "verify accepted a modified INDEX")

    def test_wrong_key(self):
        other = self.genkey("other")
        r = self.verify("--pubkey", other[:-4] + ".pub.pem")
        if r.returncode == 0:
            self.blame("axrepo", "verify accepted an index signed by a different key")

    def test_missing_signature_with_require_sig(self):
        os.unlink(os.path.join(self.repo, "INDEX.sig"))
        r = self.verify("--pubkey", self.pub, "--require-sig")
        if r.returncode == 0:
            self.blame("axrepo", "verify accepted missing INDEX.sig")

    def test_unsatisfiable_request(self):
        r = run_tool("axresolve", self.index(), "extra")
        if r.returncode != 1:
            self.blame("axresolve", "expected exit 1 for unsatisfiable request, got %d: %s" % (r.returncode, r.stdout + r.stderr))
        self.assertIn("error:", r.stderr)
        code = r.stderr.split("error:")[1].split(":")[0].strip()
        self.assertEqual(code, "E_RESOLVE", "LOGGING.md maps unsat to E_RESOLVE (axresolve/W08): " + r.stderr)
        # the failure is loggable with the documented error object
        log = os.path.join(self.tmp, "ax.jsonl")
        with self.axlog.LogWriter(log, fsync=False) as w:
            w.begin("install", ["extra"])
            w.end("failed", error={"code": code, "reason": "unsat", "msg": r.stderr.strip()})
        self.assertEqual(self.axlog.validate_file(log), [])
        last = list(self.axlog.read_log(log))[-1]
        self.assertEqual(last["result"], "failed")
        self.assertEqual(last["level"], "error")

    def test_conflicting_request(self):
        self.build_pkg("rival", "1.0-1", [], conflicts=["greeter"])
        self.ok("axrepo", "index", self.repo)
        r = run_tool("axresolve", self.index(), "greeter", "rival")
        if r.returncode != 1:
            self.blame("axresolve", "expected exit 1 for conflicting request, got %d: %s" % (r.returncode, r.stdout))
        # Final mapping (LOGGING.md, W05 35004309): resolver conflicts are E_RESOLVE with
        # reason "conflict"; E_CONFLICT is only for file ownership clashes.
        self.assertIn("E_RESOLVE", r.stderr, "axresolve (W08) error code: " + r.stderr)
        self.assertNotIn("E_CONFLICT", r.stderr)

    def test_arch_filtering(self):
        """A package of another Arch is not a candidate; Arch: any is (FORMAT.md 2.6)."""
        axresolve = axtest.load_tool("axresolve")
        d = os.path.join(self.tmp, "mixed")
        os.makedirs(d)
        self.build_pkg("onlyarm", "1.0-1", [], arch="aarch64", outdir=d)
        self.build_pkg("onlyx86", "1.0-1", [], arch="x86_64", outdir=d)
        self.build_pkg("anyarch", "1.0-1", [], arch="any", outdir=d)
        self.ok("axrepo", "index", d, "--repo", "core", "--channel", "stable", "--arch", "x86_64")
        index = os.path.join(d, "INDEX")

        def names(plan):
            return sorted(r["name"] if isinstance(r, dict) else r.name for r in plan.install)

        avail = axresolve.load_index(index)
        self.assertEqual(sorted(r["name"] for r in avail), ["anyarch", "onlyarm", "onlyx86"])
        try:
            self.assertEqual(names(axresolve.resolve(["onlyx86", "anyarch"], avail, arch="x86_64")),
                             ["anyarch", "onlyx86"])
        except Exception as e:
            self.blame("axresolve", "x86_64 host could not use x86_64/any packages: %r" % (e,))
        with self.assertRaises(axresolve.ResolveError, msg="[axresolve, owner W08] aarch64-only package was a candidate on x86_64") as cm:
            axresolve.resolve(["onlyarm"], avail, arch="x86_64")
        self.assertEqual(cm.exception.code, "E_RESOLVE")
        self.assertEqual(names(axresolve.resolve(["onlyarm", "anyarch"], avail, arch="aarch64")),
                         ["anyarch", "onlyarm"])

    def test_unknown_package_request(self):
        r = run_tool("axresolve", self.index(), "nosuchpkg")
        if r.returncode != 1:
            self.blame("axresolve", "expected exit 1 for unknown package, got %d" % r.returncode)

    def test_torn_log_tail(self):
        log = os.path.join(self.tmp, "ax.jsonl")
        with self.axlog.LogWriter(log, fsync=False) as w:
            w.begin("install", ["greeter"])
            w.log("pkg.install", pkg="greeter", ver="2.0-1")
        with open(log, "ab") as f:
            f.write(b'{"v":1,"ts":"2026-11-28T08:15')  # crash mid-write
        stats = {}
        recs = list(self.axlog.read_log(log, stats))
        self.assertEqual(len(recs), 2)
        self.assertEqual(stats["skipped"], 1)
        self.assertEqual(self.axlog.transactions(recs)[0]["result"], "incomplete")
        # next writer recovers: terminates the fragment, logs log.recover, seq continues
        with self.axlog.LogWriter(log, fsync=False) as w:
            w.log("txn.end", txn=recs[0]["txn"], result="aborted", level="error")
        events = [r["event"] for r in self.axlog.read_log(log)]
        self.assertIn("log.recover", events)
        seqs = [r["seq"] for r in self.axlog.read_log(log)]
        self.assertEqual(seqs, sorted(set(seqs)))
        r = run_tool("axlog", "--log", log)
        self.assertEqual(r.returncode, 0)
        self.assertIn("aborted", r.stdout)


if __name__ == "__main__":
    unittest.main()
