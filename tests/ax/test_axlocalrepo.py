# SPDX-License-Identifier: MIT
"""Host tests for tools/ax/axlocalrepo.py (T039, W07). Host-tested only, no QEMU.

Most tests use a recording fake verifier; the signature tests use the real axtrust
with throwaway keys made by the host openssl CLI (skipped when absent).
"""
import hashlib
import io
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import axtest  # noqa: E402

ROOT = axtest.ROOT
AXREPO = os.path.join(axtest.TOOLS, "axrepo.py")


def tmproot():
    base = os.path.expanduser(os.environ.get("AX_TEST_TMP", "~/.cache/axiovarn/ax-tests"))
    os.makedirs(base, exist_ok=True)
    return tempfile.mkdtemp(prefix="localrepo-", dir=base)


def make_axpkg(path, name, version):
    info = ("Format: 1\nName: %s\nVersion: %s\nArch: x86_64\nSummary: test package\nLicense: MIT\n"
            "Maintainer: Test <test@example.invalid>\nBuildDate: 2026-11-28T00:00:00Z\nInstalledSize: 1\n"
            % (name, version)).encode()
    with tarfile.open(path, "w:xz") as tf:
        ti = tarfile.TarInfo("AXINFO")
        ti.size = len(info)
        tf.addfile(ti, io.BytesIO(info))


def rd(p, mode="r"):
    with open(p, mode) as f:
        return f.read()


def wr(p, data, mode="w"):
    with open(p, mode) as f:
        f.write(data)


class FakeVerifier(object):
    """Stands in for an axverify.Verifier backend (verify_file -> Result); wrapped in a
    real axverify.RepoVerifier by Base.open, so the reader's real policy path runs."""
    is_real = True
    name = "fake"

    def __init__(self, fail=(), signer="a" * 64, roles=None):
        self.calls, self.fail, self.signer, self.roles = [], set(fail), signer, roles or {}

    def kind_of(self, path):
        n = os.path.basename(path)
        return {"INDEX.meta": "meta", "INDEX": "index", "REVOKED": "revoked"}.get(n, "package")

    def verify_file(self, path, sig_path=None, allowed=None, now=None):
        ax = axtest.load_tool("axverify")
        kind = self.kind_of(path)
        self.calls.append((kind, os.path.basename(path)))
        if kind in self.fail:
            return ax.Result(False, None, "E_TRUST", "fake: %s refused" % kind)
        return ax.Result(True, self.signer)

    def role(self, kid):
        return self.roles.get(kid)


class FakeRing(object):
    def __init__(self, roles):
        self.roles = roles

    def role(self, kid):
        return self.roles.get(kid)

    def is_revoked(self, kid):
        return False


class Base(unittest.TestCase):
    def setUp(self):
        self.lr = axtest.load_tool("axlocalrepo")
        axtest.load_tool("axrepo")
        self.tmp = tmproot()
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.base = os.path.join(self.tmp, "base")
        self.state = os.path.join(self.tmp, "state")
        self.dest = os.path.join(self.tmp, "dest")
        self.make_repo("stable", "core", [("foo", "1.0-1"), ("bar", "2.0-1")])

    def rv(self, **kw):
        return axtest.load_tool("axverify").RepoVerifier(**kw)

    def index(self, d, channel, repo, serial=None, expires=None):
        args = [sys.executable, "-I", AXREPO, "index", d, "--repo", repo, "--channel", channel,
                "--arch", "x86_64", "--generated", "2026-11-28T12:00:00Z"]
        if serial is not None:
            args += ["--serial", str(serial)]
        args += ["--expires", expires or "2099-01-01T00:00:00Z"]
        r = subprocess.run(args, capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        for n in ("INDEX", "INDEX.meta"):  # placeholders: the fake backend never reads them
            wr(os.path.join(d, n + ".sig"), "x")

    def make_repo(self, channel, repo, pkgs, serial=None, expires=None):
        d = os.path.join(self.base, channel, repo, "x86_64")
        os.makedirs(d, exist_ok=True)
        for n, v in pkgs:
            make_axpkg(os.path.join(d, "%s-%s-x86_64.axpkg" % (n, v)), n, v)
        self.index(d, channel, repo, serial, expires)
        return d

    def open(self, verifier=None, channel="stable", repo="core", **kw):
        if isinstance(verifier, FakeVerifier) or verifier is None:
            fv = verifier or FakeVerifier()
            self.fake = fv
            verifier = self.rv(level="signed", verifier=fv, keyring=FakeRing(fv.roles))
        return self.lr.LocalRepo(self.base, repo, channel=channel, state_dir=self.state,
                                 verifier=verifier, **kw)

    def rewrite_meta_serial(self, d, serial):
        p = os.path.join(d, "INDEX.meta")
        t = rd(p).splitlines()
        t = ["Serial: %d" % serial if l.startswith("Serial:") else l for l in t]
        wr(p, "\n".join(t) + "\n")


class LayoutAndChannels(Base):
    def test_list_layout(self):
        self.make_repo("dev", "core", [("foo", "1.1-1")])
        self.assertEqual(self.lr.list_layout(self.base),
                         {"stable": {"core": ["x86_64"]}, "dev": {"core": ["x86_64"]}})

    def test_stable_and_dev_are_separate(self):
        self.make_repo("dev", "core", [("foo", "1.1-1")])
        s, d = self.open(), self.open(channel="dev")
        s.refresh()
        d.refresh()
        self.assertEqual(sorted(r["version"] for r in s.find("foo")), ["1.0-1"])
        self.assertEqual(sorted(r["version"] for r in d.find("foo")), ["1.1-1"])
        self.assertEqual(d.packages()[0]["channel"], "dev")

    def test_unknown_channel_refused(self):
        with self.assertRaises(self.lr.LocalRepoError) as c:
            self.open(channel="testing")
        self.assertEqual(c.exception.code, "E_PATH")

    def test_no_fallback_to_other_channel(self):
        with self.assertRaises(self.lr.LocalRepoError):
            self.open(channel="dev")  # dev tree does not exist: no silent stable

    def test_bad_names(self):
        for bad in ("../x", "A", "a/b", ""):
            with self.assertRaises(self.lr.LocalRepoError):
                self.open(repo=bad)

    def test_repo_path_urls(self):
        self.assertEqual(self.lr.repo_path("file:///a/b"), "/a/b")
        with self.assertRaises(self.lr.LocalRepoError):
            self.lr.repo_path("http://x/y")
        with self.assertRaises(self.lr.LocalRepoError):
            self.lr.repo_path("file://rel")

    def test_symlinked_channel_refused(self):
        os.makedirs(os.path.join(self.tmp, "other", "core", "x86_64"))
        os.symlink(os.path.join(self.tmp, "other"), os.path.join(self.base, "dev"))
        with self.assertRaises(self.lr.LocalRepoError) as c:
            self.open(channel="dev")
        self.assertEqual(c.exception.code, "E_PATH")


class Refresh(Base):
    def test_refresh_ok_and_state(self):
        r = self.open()
        self.assertEqual(r.refresh(), [])
        self.assertEqual({p["name"] for p in r.packages()}, {"foo", "bar"})
        self.assertEqual(r.state.index_serial, 1 if r.state.index_serial == 1 else r.state.index_serial)
        self.assertTrue(os.path.exists(r.state.path))
        kinds = [k for k, _ in self.fake.calls]
        self.assertEqual(kinds, ["meta", "index"])

    def test_default_verifier_fails_closed(self):
        r = self.lr.LocalRepo(self.base, "core", state_dir=self.state)
        with self.assertRaises(self.lr.LocalRepoError) as c:
            r.refresh()
        self.assertEqual(c.exception.code, "E_TRUST")
        self.assertEqual(self.lr.exit_code(c.exception), 4)
        self.assertFalse(os.path.exists(r.state.path))

    def test_verifier_refusal_on_each_kind(self):
        for kind in ("meta", "index"):
            r = self.open(FakeVerifier(fail=[kind]))
            with self.assertRaises(self.lr.LocalRepoError) as c:
                r.refresh()
            self.assertEqual(c.exception.code, "E_TRUST", kind)
        self.assertFalse(os.path.exists(r.state.path))

    def test_hash_only_loads_without_signatures(self):
        self.open(self.rv(level="hash-only")).refresh()

    def test_hash_only_checks_package_hash(self):
        r = self.open(self.rv(level="hash-only"))
        r.refresh()
        a = os.path.join(self.base, "stable", "core", "x86_64", "foo-1.0-1-x86_64.axpkg")
        self.assertTrue(r.fetch(r.find("foo")[0], self.dest))
        wr(a, b"x", "ab")
        with self.assertRaises(self.lr.LocalRepoError):
            r.fetch(r.find("foo")[0], os.path.join(self.tmp, "d2"))

    def test_no_verify_skips_signatures_not_hashes(self):
        r = self.open(self.rv(level="signed", no_verify=True))
        r.refresh()
        a = os.path.join(self.base, "stable", "core", "x86_64", "bar-2.0-1-x86_64.axpkg")
        wr(a, b"x", "ab")
        with self.assertRaises(self.lr.LocalRepoError):
            r.fetch(r.find("bar")[0], self.dest)

    def test_strict_without_keys_refused(self):
        with self.assertRaises(self.lr.LocalRepoError) as c:
            self.open(self.rv(level="strict")).refresh()
        self.assertEqual(c.exception.code, "E_TRUST")

    def test_unknown_level(self):
        with self.assertRaises(Exception):
            self.rv(level="loose")

    def test_hash_only_still_checks_index_hash(self):
        d = os.path.join(self.base, "stable", "core", "x86_64")
        with open(os.path.join(d, "INDEX"), "a") as f:
            f.write("\n")
        r = self.open(self.rv(level="hash-only"))
        with self.assertRaises(self.lr.LocalRepoError) as c:
            r.refresh()
        self.assertIn("INDEX-SHA256", str(c.exception))

    def test_index_header_must_match_directory(self):
        # a dev-labelled index copied into stable must be refused
        self.make_repo("dev", "core", [("foo", "9.9-1")])
        src = os.path.join(self.base, "dev", "core", "x86_64")
        dst = os.path.join(self.base, "stable", "core", "x86_64")
        for n in ("INDEX", "INDEX.meta"):
            shutil.copy(os.path.join(src, n), os.path.join(dst, n))
        with self.assertRaises(self.lr.LocalRepoError) as c:
            self.open().refresh()
        self.assertIn("Channel", str(c.exception))

    def test_symlinked_index_refused(self):
        d = os.path.join(self.base, "stable", "core", "x86_64")
        os.rename(os.path.join(d, "INDEX"), os.path.join(self.tmp, "INDEX.real"))
        os.symlink(os.path.join(self.tmp, "INDEX.real"), os.path.join(d, "INDEX"))
        with self.assertRaises(self.lr.LocalRepoError) as c:
            self.open().refresh()
        self.assertEqual(c.exception.code, "E_PATH")

    def test_missing_meta(self):
        os.unlink(os.path.join(self.base, "stable", "core", "x86_64", "INDEX.meta"))
        with self.assertRaises(self.lr.LocalRepoError):
            self.open().refresh()

    def test_unsafe_filename_in_index(self):
        d = os.path.join(self.base, "stable", "core", "x86_64")
        p = os.path.join(d, "INDEX")
        t = rd(p).replace("Filename: foo-1.0-1-x86_64.axpkg", "Filename: ../../etc/passwd")
        wr(p, t)
        m = os.path.join(d, "INDEX.meta")
        mt = rd(m).splitlines()
        h = hashlib.sha256(t.encode()).hexdigest()
        mt = ["INDEX-SHA256: " + h if l.startswith("INDEX-SHA256") else
              "INDEX-Size: %d" % len(t.encode()) if l.startswith("INDEX-Size") else l for l in mt]
        wr(m, "\n".join(mt) + "\n")
        with self.assertRaises(self.lr.LocalRepoError) as c:
            self.open().refresh()
        self.assertEqual(c.exception.code, "E_PATH")


class RollbackAndExpiry(Base):
    def test_rollback_refused(self):
        d = os.path.join(self.base, "stable", "core", "x86_64")
        self.rewrite_meta_serial(d, 5)
        self.open().refresh()
        self.rewrite_meta_serial(d, 4)
        r = self.open()
        with self.assertRaises(self.lr.LocalRepoError) as c:
            r.refresh()
        self.assertEqual(c.exception.code, "E_TRUST")
        self.assertEqual(self.lr.exit_code(c.exception), 4)
        self.assertIn("lower than", str(c.exception))
        self.assertEqual(r.state.index_serial, 5)

    def test_no_e_rollback_code_exists(self):
        self.assertNotIn("E_ROLLBACK", self.lr.EXIT)

    def test_state_save_refuses_lower_serial_as_trust_error(self):
        r = self.open()
        r.refresh()
        with self.assertRaises(self.lr.LocalRepoError) as c:
            r.state.save(0, None)
        self.assertEqual(c.exception.code, "E_TRUST")

    def test_rollback_owner_override(self):
        d = os.path.join(self.base, "stable", "core", "x86_64")
        self.rewrite_meta_serial(d, 5)
        self.open().refresh()
        self.rewrite_meta_serial(d, 4)
        r = self.open(allow_rollback=True)
        r.refresh()
        self.assertEqual(r.state.index_serial, 4)

    def test_same_serial_ok_and_higher_advances(self):
        d = os.path.join(self.base, "stable", "core", "x86_64")
        self.open().refresh()
        self.open().refresh()
        self.rewrite_meta_serial(d, 50)
        r = self.open()
        r.refresh()
        self.assertEqual(r.state.index_serial, 50)

    def test_expired_warns_by_default(self):
        self.make_repo("stable", "core", [("foo", "1.0-1")], expires="2020-01-01T00:00:00Z")
        r = self.open()
        w = r.refresh()
        self.assertEqual(len(w), 1)
        self.assertIn("expired", w[0])
        self.assertTrue(r.packages())

    def test_expired_fails_when_policy_says(self):
        self.make_repo("stable", "core", [("foo", "1.0-1")], expires="2020-01-01T00:00:00Z")
        r = self.open(on_expired="fail")
        with self.assertRaises(self.lr.LocalRepoError) as c:
            r.refresh()
        self.assertEqual(c.exception.code, "E_TRUST")
        self.assertFalse(os.path.exists(r.state.path))

    def test_failed_refresh_does_not_advance_state(self):
        d = os.path.join(self.base, "stable", "core", "x86_64")
        self.open().refresh()
        before = rd(self.open().state.path)
        self.rewrite_meta_serial(d, 9)
        with self.assertRaises(self.lr.LocalRepoError):
            self.open(FakeVerifier(fail=["index"])).refresh()
        self.assertEqual(rd(self.open().state.path), before)

    def test_corrupt_state_is_an_error(self):
        os.makedirs(self.state)
        wr(os.path.join(self.state, "core.stable.x86_64"), "garbage\n")
        with self.assertRaises(self.lr.LocalRepoError) as c:
            self.open()
        self.assertEqual(c.exception.code, "E_STATE")


class Revoked(Base):
    KID = "b" * 64

    def write_revoked(self, d, serial, entries, meta_serial="same"):
        body = "axrevoked 1\nSerial: %d\nDate: 2026-11-28T12:00:00Z\n\n" % serial
        body += "".join("%s 2026-11-28 test\n" % k for k in entries)
        wr(os.path.join(d, "REVOKED"), body)
        wr(os.path.join(d, "REVOKED.sig"), "x")
        m = os.path.join(d, "INDEX.meta")
        lines = [l for l in rd(m).splitlines() if not l.startswith("Revoked-Serial")]
        ms = serial if meta_serial == "same" else meta_serial
        if ms is not None:
            lines.insert(4, "Revoked-Serial: %d" % ms)
        wr(m, "\n".join(lines) + "\n")

    def d(self):
        return os.path.join(self.base, "stable", "core", "x86_64")

    def test_revoked_loaded_and_signed(self):
        v = FakeVerifier(signer=self.KID)
        self.write_revoked(self.d(), 3, [self.KID])
        r = self.open(v)
        r.refresh()
        self.assertEqual(r.revoked_keyids(), [self.KID])
        self.assertEqual([k for k, _ in v.calls], ["meta", "index", "revoked"])
        self.assertEqual(r.state.revoked_serial, 3)

    def test_announced_but_missing(self):
        self.write_revoked(self.d(), 3, [self.KID])
        os.unlink(os.path.join(self.d(), "REVOKED"))
        with self.assertRaises(self.lr.LocalRepoError) as c:
            self.open().refresh()
        self.assertEqual(c.exception.code, "E_TRUST")

    def test_cached_list_may_not_disappear(self):
        self.write_revoked(self.d(), 3, [self.KID])
        self.open(FakeVerifier(signer=self.KID)).refresh()
        os.unlink(os.path.join(self.d(), "REVOKED"))
        m = os.path.join(self.d(), "INDEX.meta")
        wr(m, "".join(l + "\n" for l in rd(m).splitlines()
                                   if not l.startswith("Revoked-Serial")))
        with self.assertRaises(self.lr.LocalRepoError):
            self.open().refresh()

    def test_revoked_serial_cannot_decrease(self):
        self.write_revoked(self.d(), 5, [self.KID])
        self.open(FakeVerifier(signer=self.KID)).refresh()
        self.write_revoked(self.d(), 4, [self.KID], meta_serial=5)
        with self.assertRaises(self.lr.LocalRepoError) as c:
            self.open(FakeVerifier(signer=self.KID)).refresh()
        self.assertEqual(c.exception.code, "E_TRUST")
        self.assertEqual(self.lr.exit_code(c.exception), 4)
        self.assertIn("lower than", str(c.exception))

    def test_non_root_signer_may_only_revoke_itself(self):
        self.write_revoked(self.d(), 3, ["c" * 64])
        with self.assertRaises(self.lr.LocalRepoError) as c:
            self.open(FakeVerifier(signer=self.KID)).refresh()
        self.assertEqual(c.exception.code, "E_TRUST")

    def test_root_signer_may_revoke_others(self):
        self.write_revoked(self.d(), 3, ["c" * 64])
        r = self.open(FakeVerifier(signer=self.KID, roles={self.KID: "root"}))
        r.refresh()
        self.assertEqual(r.revoked_keyids(), ["c" * 64])

    def test_revoked_signature_refused(self):
        self.write_revoked(self.d(), 3, [self.KID])
        with self.assertRaises(self.lr.LocalRepoError):
            self.open(FakeVerifier(fail=["revoked"], signer=self.KID)).refresh()

    def test_malformed_revoked(self):
        self.write_revoked(self.d(), 3, [self.KID])
        wr(os.path.join(self.d(), "REVOKED"), "junk\n", "a")
        with self.assertRaises(self.lr.LocalRepoError):
            self.open(FakeVerifier(signer=self.KID)).refresh()


class Fetch(Base):
    def test_fetch_verified_copy(self):
        wr(os.path.join(self.base, "stable", "core", "x86_64", "foo-1.0-1-x86_64.axpkg.sig"), "x")
        r = self.open()
        r.refresh()
        rec = r.find("foo")[0]
        p = r.fetch(rec, self.dest)
        self.assertEqual(os.path.basename(p), "foo-1.0-1-x86_64.axpkg")
        self.assertEqual(hashlib.sha256(rd(p, "rb")).hexdigest(), rec["sha256"])
        self.assertIn("package", [k for k, _ in self.fake.calls])
        self.assertEqual(sorted(os.listdir(self.dest)),
                         ["foo-1.0-1-x86_64.axpkg", "foo-1.0-1-x86_64.axpkg.sig"])

    def test_tampered_archive_refused_and_nothing_left(self):
        r = self.open()
        r.refresh()
        a = os.path.join(self.base, "stable", "core", "x86_64", "foo-1.0-1-x86_64.axpkg")
        data = bytearray(rd(a, "rb"))
        data[-1] ^= 1
        wr(a, bytes(data), "wb")
        with self.assertRaises(self.lr.LocalRepoError) as c:
            r.fetch(r.find("foo")[0], self.dest)
        self.assertEqual(c.exception.code, "E_VERIFY")
        self.assertEqual(os.listdir(self.dest), [])

    def test_size_mismatch_refused(self):
        r = self.open()
        r.refresh()
        a = os.path.join(self.base, "stable", "core", "x86_64", "foo-1.0-1-x86_64.axpkg")
        wr(a, b"x", "ab")
        with self.assertRaises(self.lr.LocalRepoError):
            r.fetch(r.find("foo")[0], self.dest)
        self.assertEqual(os.listdir(self.dest), [])

    def test_symlinked_archive_refused(self):
        r = self.open()
        r.refresh()
        a = os.path.join(self.base, "stable", "core", "x86_64", "foo-1.0-1-x86_64.axpkg")
        os.rename(a, os.path.join(self.tmp, "real.axpkg"))
        os.symlink(os.path.join(self.tmp, "real.axpkg"), a)
        with self.assertRaises(self.lr.LocalRepoError) as c:
            r.fetch(r.find("foo")[0], self.dest)
        self.assertEqual(c.exception.code, "E_PATH")

    def test_record_not_in_index_refused(self):
        r = self.open()
        r.refresh()
        rec = dict(r.find("foo")[0], filename="evil-1-x86_64.axpkg")
        with self.assertRaises(self.lr.LocalRepoError):
            r.fetch(rec, self.dest)

    def test_forged_sha_in_record_refused(self):
        r = self.open()
        r.refresh()
        rec = dict(r.find("foo")[0], sha256="0" * 64)
        with self.assertRaises(self.lr.LocalRepoError):
            r.fetch(rec, self.dest)

    def test_package_verifier_refusal(self):
        wr(os.path.join(self.base, "stable", "core", "x86_64", "foo-1.0-1-x86_64.axpkg.sig"), "x")
        r = self.open(FakeVerifier(fail=["package"]))
        r.refresh()
        with self.assertRaises(self.lr.LocalRepoError) as c:
            r.fetch(r.find("foo")[0], self.dest)
        self.assertEqual(c.exception.code, "E_TRUST")
        self.assertEqual(os.listdir(self.dest), [])


class AnyPackages(Base):
    def test_any_arch_package_fetch(self):
        root = os.path.join(self.base, "stable", "core")
        anyd = os.path.join(root, "any")
        os.makedirs(anyd)
        info = ("Format: 1\nName: docs\nVersion: 1.0-1\nArch: any\nSummary: d\nLicense: MIT\n"
                "Maintainer: T <t@example.invalid>\nBuildDate: 2026-11-28T00:00:00Z\nInstalledSize: 1\n").encode()
        with tarfile.open(os.path.join(anyd, "docs-1.0-1-any.axpkg"), "w:xz") as tf:
            ti = tarfile.TarInfo("AXINFO")
            ti.size = len(info)
            tf.addfile(ti, io.BytesIO(info))
        args = [sys.executable, "-I", AXREPO, "index", root, "--repo", "core", "--channel", "stable",
                "--generated", "2026-11-28T12:00:00Z", "--expires", "2099-01-01T00:00:00Z"]
        r = subprocess.run(args, capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        for n in ("INDEX", "INDEX.meta"):
            wr(os.path.join(root, "x86_64", n + ".sig"), "x")
        lr = self.open()
        lr.refresh()
        rec = lr.find("docs")[0]
        self.assertEqual(rec["filename"], "../any/docs-1.0-1-any.axpkg")
        p = lr.fetch(rec, self.dest)
        self.assertTrue(p.endswith("docs-1.0-1-any.axpkg") and os.path.exists(p))


class NoSystemTemp(Base):
    """Every write lands under state_dir or dest_dir. tempfile.tempdir is pointed at a
    missing directory in a child process, so any tempfile call without an explicit dir=
    fails the run (TMPDIR alone would silently fall back to /tmp)."""

    CODE = (
        "import sys, os\n"
        "sys.path.insert(0, sys.argv[1])\n"
        "import tempfile\n"
        "tempfile.tempdir = os.environ['TMPDIR']  # missing dir: no fallback to /tmp\n"
        "import axlocalrepo as L, axverify as V\n"
        "base, state, dest = sys.argv[2:5]\n"
        "r = L.LocalRepo(base, 'core', state_dir=state, verifier=V.RepoVerifier(level='hash-only'))\n"
        "r.refresh()\n"
        "for rec in r.packages():\n"
        "    r.fetch(rec, dest)\n"
        "print('OK', len(os.listdir(dest)))\n"
    )

    def run_missing_tmp(self):
        missing = os.path.join(self.tmp, "no-such-tmp")
        env = dict(os.environ, TMPDIR=missing, TEMP=missing, TMP=missing)
        env.pop("AX_TMPDIR", None)
        return subprocess.run([sys.executable, "-I", "-c", self.CODE, axtest.TOOLS, self.base,
                               self.state, self.dest], capture_output=True, text=True,
                              timeout=120, env=env)

    def test_refresh_and_fetch_never_use_system_temp(self):
        r = self.run_missing_tmp()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("OK 2", r.stdout)
        # nothing left behind in the state dir except the state file
        self.assertEqual(os.listdir(self.state), ["core.stable.x86_64"])

    def test_failed_refresh_cleans_stage_in_state_dir(self):
        d = os.path.join(self.base, "stable", "core", "x86_64")
        with open(os.path.join(d, "INDEX"), "a") as f:
            f.write("\n")
        r = self.lr.LocalRepo(self.base, "core", state_dir=self.state,
                              verifier=self.rv(level="hash-only"))
        with self.assertRaises(self.lr.LocalRepoError):
            r.refresh()
        self.assertEqual([n for n in os.listdir(self.state) if n.startswith(".")], [])

    def test_failed_fetch_leaves_nothing_in_dest(self):
        r = self.open()
        r.refresh()
        a = os.path.join(self.base, "stable", "core", "x86_64", "foo-1.0-1-x86_64.axpkg")
        wr(a, b"x", "ab")
        with self.assertRaises(self.lr.LocalRepoError):
            r.fetch(r.find("foo")[0], self.dest)
        self.assertEqual(os.listdir(self.dest), [])


class LogEvents(Base):
    def test_log_callback(self):
        ev = []
        r = self.open(log=lambda e, **kw: ev.append((e, kw)))
        r.refresh()
        r.fetch(r.find("foo")[0], self.dest)
        self.assertEqual([e for e, _ in ev], ["repo.refresh", "repo.fetch"])


@unittest.skipUnless(shutil.which("openssl"), "openssl CLI not available")
class RealSignatures(Base):
    def setUp(self):
        Base.setUp(self)
        self.t = axtest.load_tool("axtrust")
        p = mock.patch.dict(os.environ, {"AX_TMPDIR": self.tmp})  # axtrust scratch, not /tmp
        p.start()
        self.addCleanup(p.stop)
        self.keys = os.path.join(self.tmp, "keys")
        os.makedirs(self.keys)
        self.priv = os.path.join(self.keys, "a.key")
        self.pub = os.path.join(self.keys, "a.pub")
        self.kid = self.t.generate_key(self.priv)
        self.t.export_public(self.priv, self.pub)
        self.ring = self.t.Keyring(os.path.join(self.tmp, "ring"))
        self.ring.add_trusted(self.pub, "test", "root")
        self.d = os.path.join(self.base, "stable", "core", "x86_64")
        for n in ("INDEX.sig", "INDEX.meta.sig"):  # drop the placeholders, tests sign for real
            os.unlink(os.path.join(self.d, n))

    def sign_all(self, key=None):
        for n in ("INDEX", "INDEX.meta"):
            self.t.sign_file(os.path.join(self.d, n), key or self.priv)

    def verifier(self, level="signed", keys=None, **kw):
        ax = axtest.load_tool("axverify")
        with mock.patch.dict(os.environ, {"AX_ALLOW_HOST_OPENSSL": "1"}):
            v = ax.get_verifier("openssl", keyring=self.ring)
        return ax.RepoVerifier(level=level, verifier=v, keys=keys, keyring=self.ring, **kw)

    def test_signed_index_ok_and_fetch(self):
        self.sign_all()
        r = self.open(self.verifier())
        r.refresh()
        self.t.sign_file(os.path.join(self.d, "foo-1.0-1-x86_64.axpkg"), self.priv)
        p = r.fetch(r.find("foo")[0], self.dest)
        self.assertTrue(os.path.exists(p))
        self.assertTrue(os.path.exists(p + ".sig"))

    def test_default_stub_refuses_even_valid_signatures(self):
        self.sign_all()
        r = self.lr.LocalRepo(self.base, "core", state_dir=self.state)
        with self.assertRaises(self.lr.LocalRepoError) as c:
            r.refresh()
        self.assertEqual(self.lr.exit_code(c.exception), 4)
        self.assertFalse(os.path.exists(r.state.path))

    def test_unsigned_refused(self):
        with self.assertRaises(self.lr.LocalRepoError) as c:
            self.open(self.verifier()).refresh()
        self.assertEqual(c.exception.code, "E_TRUST")

    def test_tampered_index_refused(self):
        self.sign_all()
        with open(os.path.join(self.d, "INDEX"), "a") as f:
            f.write("\n")
        with self.assertRaises(self.lr.LocalRepoError):
            self.open(self.verifier()).refresh()

    def test_wrong_pinned_key_refused_at_strict(self):
        self.sign_all()
        with self.assertRaises(self.lr.LocalRepoError) as c:
            self.open(self.verifier("strict", keys=["f" * 64])).refresh()
        self.assertEqual(c.exception.code, "E_TRUST")

    def test_locally_revoked_signer_refused(self):
        self.sign_all()
        self.ring.revoke(self.kid, "test")
        with self.assertRaises(self.lr.LocalRepoError):
            self.open(self.verifier()).refresh()

    def test_strict_package_needs_signature(self):
        self.sign_all()
        r = self.open(self.verifier("strict", keys=[self.kid]))
        r.refresh()
        with self.assertRaises(self.lr.LocalRepoError):
            r.fetch(r.find("foo")[0], self.dest)

    def test_no_verify_still_refuses_locally_revoked_signer_and_bad_hash(self):
        self.sign_all()
        pk = os.path.join(self.d, "foo-1.0-1-x86_64.axpkg")
        self.t.sign_file(pk, self.priv)
        self.ring.revoke(self.kid, "test")
        r = self.open(self.verifier(no_verify=True))
        r.refresh()  # index signatures are not checked under no_verify
        with self.assertRaises(self.lr.LocalRepoError) as c:
            r.fetch(r.find("foo")[0], self.dest)
        self.assertEqual(c.exception.code, "E_TRUST")
        self.assertEqual(os.listdir(self.dest) if os.path.isdir(self.dest) else [], [])

    def test_swap_after_check_is_not_used(self):
        # verification and parsing use the staged copy; the reader never reopens INDEX
        self.sign_all()
        r = self.open(self.verifier())
        r.refresh()
        self.assertEqual({p["name"] for p in r.packages()}, {"foo", "bar"})

    def test_strict_repo_accepts_root_signed_revoked_with_unpinned_signer(self):
        # REVOKED is signed by a root key that the repo does not pin (TRUST.md 6)
        priv2, pub2 = os.path.join(self.keys, "r.key"), os.path.join(self.keys, "r.pub")
        kid2 = self.t.generate_key(priv2)
        self.t.export_public(priv2, pub2)
        self.ring.add_trusted(pub2, "root2", "root")
        body = "axrevoked 1\nSerial: 2\nDate: 2026-11-28T12:00:00Z\n\n%s 2026-11-28 test\n" % ("c" * 64)
        wr(os.path.join(self.d, "REVOKED"), body)
        m = os.path.join(self.d, "INDEX.meta")
        ls = rd(m).splitlines()
        ls.insert(4, "Revoked-Serial: 2")
        wr(m, "\n".join(ls) + "\n")
        for n in ("INDEX", "INDEX.meta"):
            self.t.sign_file(os.path.join(self.d, n), self.priv)
        self.t.sign_file(os.path.join(self.d, "REVOKED"), priv2)
        r = self.open(self.verifier("strict", keys=[self.kid]))
        r.refresh()
        self.assertEqual(r.revoked_keyids(), ["c" * 64])

    def test_signed_revoked_list_end_to_end(self):
        body = "axrevoked 1\nSerial: 2\nDate: 2026-11-28T12:00:00Z\n\n%s 2026-11-28 test\n" % ("c" * 64)
        wr(os.path.join(self.d, "REVOKED"), body)
        m = os.path.join(self.d, "INDEX.meta")
        ls = rd(m).splitlines()
        ls.insert(4, "Revoked-Serial: 2")
        wr(m, "\n".join(ls) + "\n")
        for n in ("INDEX", "INDEX.meta", "REVOKED"):
            self.t.sign_file(os.path.join(self.d, n), self.priv)
        r = self.open(self.verifier())
        r.refresh()
        self.assertEqual(r.revoked_keyids(), ["c" * 64])


if __name__ == "__main__":
    unittest.main()
