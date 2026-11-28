# SPDX-License-Identifier: MIT
"""Host tests for tools/ax/axrepo.py (stanza INDEX + INDEX.meta).

Written against docs/ax/REPOSITORY.md draft 3 (0f63f49e) and axrepo.py
e26fa723 (W11). Real packages are built with tools/ax/axpkg.py, so axpkg,
axmeta and axrepo must sit in the same directory (AX_TOOLS_DIR or tools/ax).
Signature smoke tests only check that sign/verify work end to end and that
tampering is caught; trust policy is W14's area.
"""
import hashlib
import os
import shutil
import subprocess
import sys
import unittest

import axtest

axrepo = None
axmeta = None

GEN = "2026-11-28T12:00:00Z"


def setUpModule():
    global axrepo, axmeta
    axmeta = axtest.load_tool("axmeta")
    axtest.load_tool("axpkg")
    axrepo = axtest.load_tool("axrepo")


def info(name, version, arch="x86_64", extra=""):
    return ("Name: %s\nVersion: %s\nArch: %s\nSummary: test package %s\nLicense: MIT\n"
            "Maintainer: Package Team <packages@example.invalid>\n%s" % (name, version, arch, name, extra))


class RepoCase(unittest.TestCase):
    def setUp(self):
        self.tmp = axtest.mkdtemp("axrepo-test-")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.dir = os.path.join(self.tmp, "stable", "core", "x86_64")
        os.makedirs(self.dir)
        self.n = 0

    def env(self):
        e = dict(os.environ)
        e["SOURCE_DATE_EPOCH"] = "1764331200"  # 2026-11-28T12:00:00Z
        return e

    def run_tool(self, script, *argv):
        return subprocess.run([sys.executable, "-I", os.path.join(axtest.TOOLS, script), *argv],
                              env=self.env(), capture_output=True, text=True, timeout=120)

    def pkg(self, name, version, arch="x86_64", extra="", dest=None, payload=b"x"):
        self.n += 1
        src = os.path.join(self.tmp, "src%d" % self.n)
        os.makedirs(os.path.join(src, "root", "usr", "share"))
        with open(os.path.join(src, "AXINFO"), "w") as f:
            f.write(info(name, version, arch, extra))
        with open(os.path.join(src, "root", "usr", "share", name), "wb") as f:
            f.write(payload)
        r = self.run_tool("axpkg.py", "build", src, "-o", dest or self.dir)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout.strip()

    def index(self, *extra, d=None):
        return self.run_tool("axrepo.py", "index", d or self.dir, "--generated", GEN, *extra)

    def verify(self, *extra, d=None):
        r = self.run_tool("axrepo.py", "verify", d or self.dir, *extra)
        fails = [l[5:] for l in r.stdout.splitlines() if l.startswith("FAIL ")]
        return r, fails

    def read(self, name, d=None):
        with open(os.path.join(d or self.dir, name), "rb") as f:
            return f.read()

    def write(self, name, data, d=None):
        with open(os.path.join(d or self.dir, name), "wb") as f:
            f.write(data)

    def stanzas(self, d=None):
        text = self.read("INDEX", d).decode("utf-8")
        return [dict(l.split(": ", 1) for l in blk.split("\n") if l and not l.startswith(" "))
                for blk in text.split("\n\n") if blk.strip()]

    def populate(self):
        self.pkg("bravo", "1.0-1")
        self.pkg("alpha", "2.0-1")
        self.pkg("alpha", "10.0-1")
        self.pkg("alpha", "1:1.0-1")
        r = self.index()
        self.assertEqual(r.returncode, 0, r.stderr)


class IndexTests(RepoCase):
    def test_header_and_stanza_fields(self):
        p = self.pkg("alpha", "1.0-1", extra="Depends: libc >= 1.2.0, sh | busybox\nProvides: greeter\n"
                                              "Description: long text\n")
        self.assertEqual(self.index().returncode, 0)
        hdr, *pk = self.stanzas()
        self.assertEqual(hdr["Index-Format"], "1")
        self.assertEqual((hdr["Repo"], hdr["Channel"], hdr["Arch"]), ("core", "stable", "x86_64"))
        self.assertEqual(hdr["Generated"], GEN)
        self.assertEqual(hdr["Packages"], "1")
        self.assertTrue(hdr["Generator"].startswith("axrepo"))
        (s,) = pk
        self.assertEqual((s["Name"], s["Version"], s["Arch"]), ("alpha", "1.0-1", "x86_64"))
        self.assertEqual(s["Filename"], os.path.basename(p))
        self.assertEqual(s["Size"], str(os.path.getsize(p)))
        with open(p, "rb") as f:
            self.assertEqual(s["SHA256"], hashlib.sha256(f.read()).hexdigest())
        self.assertEqual(s["Depends"], "libc >= 1.2.0, sh | busybox")
        self.assertEqual(s["Provides"], "greeter")
        for k in ("Summary", "License", "Maintainer", "BuildDate", "InstalledSize"):
            self.assertIn(k, s)
        self.assertNotIn("Format", s)       # header has Index-Format instead
        self.assertNotIn("Description", s)  # omitted to keep the index small

    def test_stdout_and_defaults_from_path(self):
        self.pkg("alpha", "1.0-1")
        r = self.index()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("(1 packages)", r.stdout)
        self.assertIn("serial 1", r.stdout)

    def test_explicit_repo_channel_arch_override(self):
        d = os.path.join(self.tmp, "flat")
        os.makedirs(d)
        self.pkg("alpha", "1.0-1", dest=d)
        r = self.index("--repo", "mine", "--channel", "dev", "--arch", "x86_64", d=d)
        self.assertEqual(r.returncode, 0, r.stderr)
        hdr = self.stanzas(d)[0]
        self.assertEqual((hdr["Repo"], hdr["Channel"]), ("mine", "dev"))

    def test_sort_name_then_version_descending(self):
        self.populate()
        got = [(s["Name"], s["Version"]) for s in self.stanzas()[1:]]
        self.assertEqual(got, [("alpha", "1:1.0-1"), ("alpha", "10.0-1"), ("alpha", "2.0-1"),
                               ("bravo", "1.0-1")])

    def test_deterministic_bytes(self):
        self.populate()
        a = (self.read("INDEX"), self.read("INDEX.meta"))
        self.assertEqual(self.index("--serial", "1").returncode, 0)
        self.assertEqual((self.read("INDEX"), self.read("INDEX.meta")), a)

    def test_format_lf_no_tabs_blank_line_separated(self):
        self.populate()
        raw = self.read("INDEX")
        self.assertNotIn(b"\r", raw)
        self.assertNotIn(b"\t", raw)
        self.assertTrue(raw.endswith(b"\n"))
        self.assertEqual(raw.count(b"\n\n"), 4)  # header + 4 stanzas, one blank line between each
        raw.decode("utf-8")

    def test_ignores_non_axpkg_files(self):
        self.pkg("alpha", "1.0-1")
        self.write("README.txt", b"hi")
        self.write("alpha.axpkg.sig", b"sig")
        os.mkdir(os.path.join(self.dir, "sub.axpkg"))
        self.assertEqual(self.index().returncode, 0)
        self.assertEqual(len(self.stanzas()) - 1, 1)

    def test_empty_repo(self):
        r = self.index()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.stanzas()[0]["Packages"], "0")
        self.assertEqual(self.verify()[0].returncode, 0)

    def test_duplicate_equal_versions_refused(self):
        # FORMAT.md 6.3: revisions 1 and 01 compare equal; REPOSITORY.md 5: no equal versions twice.
        self.pkg("alpha", "1.0-1")
        self.pkg("alpha", "1.0-01")
        r = self.index()
        self.assertEqual(r.returncode, 2, r.stdout)  # documented: exit 2 for every index refusal
        self.assertFalse(os.path.exists(os.path.join(self.dir, "INDEX")))

    def test_same_name_any_and_arch_specific_equal_version_refused(self):
        # W11 874abaf2: same Name and equal version as both `any` and arch-specific is refused.
        self.pkg("alpha", "1.0-1")
        self.pkg("alpha", "1.0-1", arch="any")
        r = self.index()
        self.assertEqual(r.returncode, 2, r.stdout)

    def test_same_name_any_and_arch_specific_different_version_allowed(self):
        self.pkg("alpha", "1.0-1")
        self.pkg("alpha", "2.0-1", arch="any")
        r = self.index()
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_broken_archive_refused(self):
        self.pkg("alpha", "1.0-1")
        self.write("broken-1.0-1-x86_64.axpkg", b"not an archive")
        r = self.index()
        self.assertNotEqual(r.returncode, 0)  # broken archive: refusal; exit code per docstring is 2
        self.assertEqual(r.returncode, 2)

    def test_dir_missing_is_exit_2(self):
        r = self.run_tool("axrepo.py", "index", os.path.join(self.tmp, "nope"))
        self.assertEqual(r.returncode, 2)

    def test_index_needs_path_components_or_flags(self):
        d = os.path.join(self.tmp, "x")
        os.makedirs(d)
        r = self.run_tool("axrepo.py", "index", d)
        self.assertEqual(r.returncode, 2, r.stdout)


class MetaTests(RepoCase):
    def meta(self, d=None):
        return dict(l.split(": ", 1) for l in self.read("INDEX.meta", d).decode().splitlines() if l)

    def test_meta_fields(self):
        self.populate()
        m = self.meta()
        self.assertEqual(m["Index-Format"], "1")
        self.assertEqual(m["Generated"], GEN)
        self.assertEqual(m["Serial"], "1")
        self.assertEqual(m["INDEX-SHA256"], hashlib.sha256(self.read("INDEX")).hexdigest())
        self.assertEqual(m["INDEX-Size"], str(len(self.read("INDEX"))))
        self.assertIn("Expires", m)

    def test_expires_default_30_days(self):
        self.populate()
        self.assertEqual(self.meta()["Expires"], "2026-12-28T12:00:00Z")

    def test_explicit_expires_and_serial(self):
        self.pkg("alpha", "1.0-1")
        self.assertEqual(self.index("--serial", "41", "--expires", "2027-01-01T00:00:00Z").returncode, 0)
        m = self.meta()
        self.assertEqual((m["Serial"], m["Expires"]), ("41", "2027-01-01T00:00:00Z"))

    def test_serial_increments_on_regeneration(self):
        self.pkg("alpha", "1.0-1")
        self.index()
        self.assertEqual(self.meta()["Serial"], "1")
        self.index()
        self.assertEqual(self.meta()["Serial"], "2")
        self.index()
        self.assertEqual(self.meta()["Serial"], "3")

    def test_bad_timestamps_rejected(self):
        self.pkg("alpha", "1.0-1")
        for flag in ("--generated", "--expires"):
            r = self.run_tool("axrepo.py", "index", self.dir, flag, "yesterday")
            self.assertEqual(r.returncode, 2, (flag, r.stdout, r.stderr))


class VerifyTests(RepoCase):
    def test_ok(self):
        self.populate()
        r, fails = self.verify()
        self.assertEqual((r.returncode, fails), (0, []))
        self.assertEqual(r.stdout.strip(), "%s: 0 problem(s)" % self.dir)

    def test_missing_archive(self):
        self.populate()
        os.remove(os.path.join(self.dir, "bravo-1.0-1-x86_64.axpkg"))
        r, fails = self.verify()
        self.assertEqual(r.returncode, 1)
        self.assertTrue(any("bravo-1.0-1-x86_64.axpkg" in f and "missing" in f for f in fails), fails)
        self.assertIn("1 problem(s)", r.stdout.splitlines()[-1])

    def test_content_change_same_size(self):
        self.populate()
        p = os.path.join(self.dir, "bravo-1.0-1-x86_64.axpkg")
        with open(p, "rb") as f:
            data = bytearray(f.read())
        data[-1] ^= 0xFF
        with open(p, "wb") as f:
            f.write(bytes(data))
        r, fails = self.verify()
        self.assertEqual(r.returncode, 1)
        self.assertTrue(any("sha256" in f.lower() for f in fails), fails)
        self.assertFalse(any("size" in f.lower() for f in fails), fails)

    def test_size_change(self):
        self.populate()
        p = os.path.join(self.dir, "bravo-1.0-1-x86_64.axpkg")
        with open(p, "ab") as f:
            f.write(b"junk")
        r, fails = self.verify()
        self.assertEqual(r.returncode, 1)
        self.assertTrue(any("size" in f.lower() for f in fails), fails)

    def test_unindexed_archive(self):
        self.populate()
        self.pkg("charlie", "1.0-1")
        r, fails = self.verify()
        self.assertEqual(r.returncode, 1)
        self.assertTrue(any("charlie" in f for f in fails), fails)

    def test_packages_count_mismatch(self):
        self.populate()
        self.fix_index(lambda t: t.replace("Packages: 4", "Packages: 9"))
        r, fails = self.verify()
        self.assertEqual(r.returncode, 1)
        self.assertTrue(any("Packages" in f for f in fails), fails)

    def fix_index(self, fn, refresh_meta=True):
        """Edit INDEX text; optionally recompute INDEX.meta so only the edit is wrong."""
        text = fn(self.read("INDEX").decode())
        self.write("INDEX", text.encode())
        if refresh_meta:
            meta = self.read("INDEX.meta").decode().splitlines()
            out = []
            for l in meta:
                if l.startswith("INDEX-SHA256:"):
                    l = "INDEX-SHA256: " + hashlib.sha256(text.encode()).hexdigest()
                elif l.startswith("INDEX-Size:"):
                    l = "INDEX-Size: %d" % len(text.encode())
                out.append(l)
            self.write("INDEX.meta", ("\n".join(out) + "\n").encode())

    def test_unsorted_index(self):
        self.populate()

        def swap(t):
            blocks = t.rstrip("\n").split("\n\n")
            blocks[1], blocks[4] = blocks[4], blocks[1]
            return "\n\n".join(blocks) + "\n"
        self.fix_index(swap)
        r, fails = self.verify()
        self.assertEqual(r.returncode, 1)
        self.assertTrue(any("sort" in f.lower() or "order" in f.lower() for f in fails), fails)

    def test_index_tampered_without_meta_update(self):
        self.populate()
        self.fix_index(lambda t: t.replace("Generator: ", "Generator: x"), refresh_meta=False)
        r, fails = self.verify()
        self.assertEqual(r.returncode, 1)
        self.assertTrue(any("INDEX-SHA256" in f or "INDEX-Size" in f or "sha256" in f.lower()
                            for f in fails), fails)

    def test_bad_filename_in_index_is_not_followed(self):
        self.populate()
        outside = os.path.join(self.tmp, "outside.axpkg")
        shutil.copy(os.path.join(self.dir, "bravo-1.0-1-x86_64.axpkg"), outside)
        self.fix_index(lambda t: t.replace("Filename: bravo-1.0-1-x86_64.axpkg",
                                            "Filename: ../../../outside.axpkg"))
        r, fails = self.verify()
        self.assertEqual(r.returncode, 1, "a Filename escaping the repo dir must be a problem")

    def test_missing_required_key_in_stanza(self):
        self.populate()
        self.fix_index(lambda t: t.replace("License: MIT\n", "", 1))
        r, fails = self.verify()
        self.assertEqual(r.returncode, 1)

    def test_duplicate_key_in_stanza(self):
        self.populate()
        self.fix_index(lambda t: t.replace("Repo: core\n", "Repo: core\nRepo: core\n", 1))
        r, fails = self.verify()
        self.assertNotEqual(r.returncode, 0)

    def test_higher_index_format_is_error(self):
        self.populate()
        self.fix_index(lambda t: t.replace("Index-Format: 1", "Index-Format: 2", 1))
        r, fails = self.verify()
        self.assertNotEqual(r.returncode, 0)

    def test_prev_meta_serial_rollback(self):
        self.populate()
        prev = os.path.join(self.tmp, "prev.meta")
        with open(prev, "wb") as f:
            f.write(self.read("INDEX.meta").replace(b"Serial: 1", b"Serial: 5"))
        r, fails = self.verify("--prev-meta", prev)
        self.assertEqual(r.returncode, 1)
        self.assertTrue(any("serial" in f.lower() for f in fails), fails)

    def test_prev_meta_equal_or_lower_ok(self):
        self.populate()
        prev = os.path.join(self.tmp, "prev.meta")
        with open(prev, "wb") as f:
            f.write(self.read("INDEX.meta"))
        self.assertEqual(self.verify("--prev-meta", prev)[0].returncode, 0)

    def test_every_problem_reported(self):
        self.populate()
        os.remove(os.path.join(self.dir, "bravo-1.0-1-x86_64.axpkg"))
        self.pkg("charlie", "1.0-1")
        r, fails = self.verify()
        self.assertGreaterEqual(len(fails), 2)
        self.assertIn("%d problem(s)" % len(fails), r.stdout.splitlines()[-1])

    def test_missing_index_files_exit_2(self):
        self.pkg("alpha", "1.0-1")
        r, _ = self.verify()
        self.assertEqual(r.returncode, 2)
        self.assertTrue(r.stderr)
        self.index()
        os.remove(os.path.join(self.dir, "INDEX.meta"))
        self.assertEqual(self.verify()[0].returncode, 2)

    def test_unreadable_index_exit_2(self):
        self.pkg("alpha", "1.0-1")
        self.write("INDEX", b"\xff\xfe not utf8")
        self.write("INDEX.meta", b"Serial: 1\n")
        self.assertEqual(self.verify()[0].returncode, 2)

    def test_not_a_directory_exit_2(self):
        r = self.run_tool("axrepo.py", "verify", os.path.join(self.tmp, "nope"))
        self.assertEqual(r.returncode, 2)

    def test_no_subcommand_usage_error(self):
        self.assertEqual(self.run_tool("axrepo.py").returncode, 2)


class RepoModeTests(RepoCase):
    """REPOSITORY.md 3: any/ stanzas are copied into every arch INDEX."""

    def setUp(self):
        super().setUp()
        self.repo = os.path.join(self.tmp, "stable", "extra")
        self.x86 = os.path.join(self.repo, "x86_64")
        self.arm = os.path.join(self.repo, "aarch64")
        self.any = os.path.join(self.repo, "any")
        for d in (self.x86, self.arm, self.any):
            os.makedirs(d)
        self.pkg("tool", "1.0-1", dest=self.x86)
        self.pkg("tool", "1.0-1", arch="aarch64", dest=self.arm)
        self.pkg("data", "3.0-1", arch="any", dest=self.any)

    def index_repo(self):
        return self.run_tool("axrepo.py", "index", self.repo, "--generated", GEN)

    def test_any_stanzas_copied_into_every_arch_index(self):
        r = self.index_repo()
        self.assertEqual(r.returncode, 0, r.stderr)
        for d in (self.x86, self.arm):
            hdr, *pk = self.stanzas(d)
            self.assertEqual(hdr["Packages"], "2")
            by = {s["Name"]: s for s in pk}
            self.assertEqual(by["data"]["Arch"], "any")
            self.assertEqual(by["data"]["Filename"], "../any/data-3.0-1-any.axpkg")
            self.assertEqual(by["tool"]["Filename"].count("/"), 0)

    def test_header_repo_channel_arch_from_path(self):
        self.index_repo()
        hdr = self.stanzas(self.arm)[0]
        self.assertEqual((hdr["Repo"], hdr["Channel"], hdr["Arch"]), ("extra", "stable", "aarch64"))

    def test_any_dir_gets_no_index(self):
        self.index_repo()
        self.assertFalse(os.path.exists(os.path.join(self.any, "INDEX")))

    def test_archive_stored_once(self):
        self.index_repo()
        self.assertEqual([f for f in os.listdir(self.x86) if "data" in f], [])

    def test_verify_each_arch_ok(self):
        self.index_repo()
        for d in (self.x86, self.arm):
            r, fails = self.verify(d=d)
            self.assertEqual((r.returncode, fails), (0, []), d)

    def test_verify_detects_missing_any_archive(self):
        self.index_repo()
        os.remove(os.path.join(self.any, "data-3.0-1-any.axpkg"))
        r, fails = self.verify(d=self.x86)
        self.assertEqual(r.returncode, 1)

    def test_verify_detects_unindexed_any_archive(self):
        self.index_repo()
        self.pkg("more", "1.0-1", arch="any", dest=self.any)
        r, fails = self.verify(d=self.x86)
        self.assertEqual(r.returncode, 1)
        self.assertTrue(any("more" in f for f in fails), fails)

    def test_dotdot_only_allowed_as_any_form(self):
        self.index_repo()
        shutil.copy(os.path.join(self.any, "data-3.0-1-any.axpkg"), os.path.join(self.tmp, "o.axpkg"))
        text = self.read("INDEX", self.x86).decode()
        text = text.replace("../any/data-3.0-1-any.axpkg", "../../o.axpkg")
        self.write("INDEX", text.encode(), self.x86)
        r, fails = self.verify(d=self.x86)
        self.assertEqual(r.returncode, 1)

    def test_any_stanza_with_non_any_filename_is_problem(self):
        self.index_repo()
        text = self.read("INDEX", self.x86).decode()
        self.write("INDEX", text.replace("Filename: ../any/", "Filename: ../x86_64/").encode(), self.x86)
        self.assertEqual(self.verify(d=self.x86)[0].returncode, 1)


class LoadIndexTests(RepoCase):
    def test_load_index_records(self):
        self.pkg("alpha", "1.0-1", extra="Depends: libc >= 1.2.0, sh | busybox\nConflicts: old << 2\n"
                                          "Provides: g, h = 1\n")
        self.index()
        (rec,) = axrepo.load_index(os.path.join(self.dir, "INDEX"))
        self.assertEqual((rec["name"], rec["version"], rec["arch"]), ("alpha", "1.0-1", "x86_64"))
        self.assertIsInstance(rec["size"], int)
        self.assertEqual(rec["depends"], ["libc >= 1.2.0", "sh | busybox"])
        self.assertEqual(rec["conflicts"], ["old << 2"])
        self.assertEqual(rec["provides"], ["g", "h = 1"])
        self.assertEqual((rec["repo"], rec["channel"]), ("core", "stable"))
        self.assertEqual(rec["priority"], 50)

    def test_load_index_priority_argument(self):
        self.pkg("alpha", "1.0-1")
        self.index()
        (rec,) = axrepo.load_index(os.path.join(self.dir, "INDEX"), priority=100)
        self.assertEqual(rec["priority"], 100)

    def test_load_index_rejects_missing_header(self):
        p = os.path.join(self.tmp, "INDEX")
        with open(p, "w") as f:
            f.write("Name: a\nVersion: 1\nArch: any\n")
        with self.assertRaises(Exception):
            axrepo.load_index(p)


@unittest.skipUnless(shutil.which("openssl"), "openssl not installed")
class SignSmokeTests(RepoCase):
    """End-to-end smoke only. Trust policy and signature format are W14's tests."""

    def setUp(self):
        super().setUp()
        self.key = os.path.join(self.tmp, "k.pem")
        self.pub = os.path.join(self.tmp, "k.pub.pem")
        for argv in (["genpkey", "-algorithm", "ed25519", "-out", self.key],):
            subprocess.run(["openssl", *argv], check=True, capture_output=True)
        subprocess.run(["openssl", "pkey", "-in", self.key, "-pubout", "-out", self.pub],
                       check=True, capture_output=True)
        self.populate()

    def sign(self):
        r = self.run_tool("axrepo.py", "sign", self.dir, "--key", self.key)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r

    def test_sign_writes_both_sig_files_and_verifies(self):
        r = self.sign()
        self.assertTrue(os.path.isfile(os.path.join(self.dir, "INDEX.sig")))
        self.assertTrue(os.path.isfile(os.path.join(self.dir, "INDEX.meta.sig")))
        self.assertEqual(r.stdout.count("signed "), 2)
        v, fails = self.verify("--pubkey", self.pub)
        self.assertEqual((v.returncode, fails), (0, []))

    def test_tampered_index_fails_signature(self):
        self.sign()
        raw = self.read("INDEX")
        self.write("INDEX", raw.replace(b"Generator: ", b"Generator: x", 1))
        v, fails = self.verify("--pubkey", self.pub)
        self.assertEqual(v.returncode, 1)

    def test_wrong_key_fails(self):
        self.sign()
        other = os.path.join(self.tmp, "o.pem")
        otherpub = os.path.join(self.tmp, "o.pub.pem")
        subprocess.run(["openssl", "genpkey", "-algorithm", "ed25519", "-out", other],
                       check=True, capture_output=True)
        subprocess.run(["openssl", "pkey", "-in", other, "-pubout", "-out", otherpub],
                       check=True, capture_output=True)
        self.assertEqual(self.verify("--pubkey", otherpub)[0].returncode, 1)

    def test_missing_sig_with_key_fails_and_unsigned_ok_without(self):
        self.assertEqual(self.verify()[0].returncode, 0)           # hash-only
        self.assertEqual(self.verify("--pubkey", self.pub)[0].returncode, 1)

    def test_require_sig_without_key_option_fails(self):
        self.sign()
        self.assertNotEqual(self.verify("--require-sig")[0].returncode, 0)

    def signer(self):
        for l in self.read("INDEX.sig").decode().splitlines():
            if l.startswith("signer: "):
                return l[len("signer: "):]
        self.fail("no signer line in INDEX.sig")

    def keyring(self, trusted=True, revoked=False):
        kr = os.path.join(self.tmp, "keys")
        sid = self.signer()
        os.makedirs(os.path.join(kr, "trusted"))
        os.makedirs(os.path.join(kr, "revoked"))
        if trusted:
            shutil.copy(self.pub, os.path.join(kr, "trusted", sid + ".pub"))
        if revoked:
            with open(os.path.join(kr, "revoked", sid + ".rev"), "w") as f:
                f.write("revoked\n")
        return kr

    def test_keyring_trusted_signer_ok(self):
        self.sign()
        v, fails = self.verify("--keyring", self.keyring())
        self.assertEqual((v.returncode, fails), (0, []))

    def test_keyring_unknown_signer_fails(self):
        self.sign()
        v, fails = self.verify("--keyring", self.keyring(trusted=False))
        self.assertEqual(v.returncode, 1)
        self.assertTrue(any("keyring" in f for f in fails), fails)

    def test_revoked_signer_denied_even_if_trusted_or_pubkey_given(self):
        self.sign()
        kr = self.keyring(revoked=True)
        for opts in (("--keyring", kr), ("--keyring", kr, "--pubkey", self.pub)):
            v, fails = self.verify(*opts)
            self.assertEqual(v.returncode, 1, opts)
            self.assertTrue(any("revoked" in f for f in fails), fails)

    def test_sig_for_other_file_rejected(self):
        self.sign()
        # a valid INDEX.meta.sig must not be accepted as INDEX.sig
        shutil.copy(os.path.join(self.dir, "INDEX.meta.sig"), os.path.join(self.dir, "INDEX.sig"))
        self.assertEqual(self.verify("--pubkey", self.pub)[0].returncode, 1)

    def test_sign_does_not_modify_private_key(self):
        with open(self.key, "rb") as f:
            before = f.read()
        self.sign()
        with open(self.key, "rb") as f:
            self.assertEqual(f.read(), before)


if __name__ == "__main__":
    unittest.main()
