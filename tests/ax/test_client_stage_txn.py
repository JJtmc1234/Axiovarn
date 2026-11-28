# SPDX-License-Identifier: MIT
"""Host tests for tools/ax/axstage.py (W04) and tools/ax/axtxn.py (W05), task T039.

Spec first: written from docs/ax/TRANSACTIONS.md and docs/ax/FORMAT.md. All calls to the tools
go through the Adapter class below, so the real names are a one-place change. Cases whose
tool or interface is not available are skipped with a reason, never reported as passing.
Archives are built here with tarfile (independent of axpkg) so malicious members can exist.
Scratch: ~/.cache/axiovarn/ax-tests (AX_TEST_TMP overrides), private mktemp dir; no /tmp, no host root, no core-dumping signals.
"""
import hashlib
import io
import os
import shutil
import tarfile
import tempfile
import unittest

import axtest

SCRATCH = os.environ.get("AX_TEST_TMP") or os.path.join(os.path.expanduser("~"), ".cache", "axiovarn", "ax-tests")


def mktemp(prefix):
    os.makedirs(SCRATCH, exist_ok=True)
    return tempfile.mkdtemp(prefix=prefix, dir=SCRATCH)


# ---------------------------------------------------------------- archive builders

INFO = ("Format: 1\nName: {name}\nVersion: {version}\nArch: any\nSummary: test package\n"
        "License: MIT\nMaintainer: Test <t@example.invalid>\nBuildDate: 2026-11-28T12:00:00Z\n"
        "InstalledSize: {size}\n")


def _sha(b):
    return hashlib.sha256(b).hexdigest()


class Member:
    """One raw tar member under data/. kind: f (file), d, l (symlink), h (hardlink), c (chardev),
    p (fifo). `path` is written verbatim (so tests can use '..', absolute paths, backslashes)."""

    def __init__(self, path, data=b"", kind="f", mode=0o644, target=None):
        self.path, self.data, self.kind, self.mode, self.target = path, data, kind, mode, target


def build_axpkg(dest, name="pkg", version="1.0-1", members=(), config=(), prefix="data/",
                manifest=True, extra_top=()):
    """Write an .axpkg (xz tar) with AXINFO, AXFILES, optional AXCONFIG and the given members.
    Returns dest. Member paths are placed under `prefix` verbatim, even if unsafe."""
    files = [m for m in members if m.kind == "f"]
    info = INFO.format(name=name, version=version, size=sum(len(m.data) for m in files))
    lines = []
    for m in sorted(members, key=lambda m: m.path):
        p = "/" + m.path.lstrip("/")
        if m.kind == "f":
            lines.append("f %04o 0:0 %d %s %s" % (m.mode, len(m.data), _sha(m.data), p))
        elif m.kind == "d":
            lines.append("d %04o 0:0 0 - %s" % (m.mode, p))
    axfiles = "\n".join(lines) + ("\n" if lines else "")
    axconfig = "".join(c + "\n" for c in config)
    with tarfile.open(dest, "w:xz", format=tarfile.PAX_FORMAT) as tf:
        def add(n, b, mode=0o644):
            ti = tarfile.TarInfo(n)
            ti.size, ti.mode, ti.mtime = len(b), mode, 0
            tf.addfile(ti, io.BytesIO(b))
        add("AXINFO", info.encode())
        if manifest:
            add("AXFILES", axfiles.encode())
        if config:
            add("AXCONFIG", axconfig.encode())
        for n, b in extra_top:
            add(n, b)
        for m in members:
            ti = tarfile.TarInfo(prefix + m.path)
            ti.mode, ti.mtime = m.mode, 0
            if m.kind == "f":
                ti.size = len(m.data)
                tf.addfile(ti, io.BytesIO(m.data))
            elif m.kind == "d":
                ti.type = tarfile.DIRTYPE
                tf.addfile(ti)
            elif m.kind == "l":
                ti.type, ti.linkname = tarfile.SYMTYPE, m.target
                tf.addfile(ti)
            elif m.kind == "h":
                ti.type, ti.linkname = tarfile.LNKTYPE, m.target
                tf.addfile(ti)
            elif m.kind == "c":
                ti.type, ti.devmajor, ti.devminor = tarfile.CHRTYPE, 1, 3
                tf.addfile(ti)
            elif m.kind == "p":
                ti.type = tarfile.FIFOTYPE
                tf.addfile(ti)
    return dest


# ---------------------------------------------------------------- axstage (W04)

import subprocess
import sys


class StageBase(unittest.TestCase):
    """Real axstage against a rootfs DIRECTORY with an .ax-root marker (made here, as `ax init` would)."""

    def setUp(self):
        self.axstage = axtest.load_tool("axstage")
        self.axpkg = axtest.load_tool("axpkg")
        self.axsandbox = axtest.load_tool("axsandbox")
        self.tmp = mktemp("stage-")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.root = os.path.join(self.tmp, "root")
        self.outside = os.path.join(self.tmp, "outside")
        os.makedirs(self.outside)
        self.axsandbox.init_root(self.root)          # the only way to make a root (strict marker)
        os.makedirs(os.path.join(self.root, "var/lib/ax/staging"))
        self.undo = os.path.join(self.root, "var/lib/ax/snapshots/t1/undo")
        self.n = 0

    def stagedir(self):
        self.n += 1
        return os.path.join(self.root, "var/lib/ax/staging", "s%d" % self.n)

    def pkg(self, **kw):
        self.n += 1
        return build_axpkg(os.path.join(self.tmp, "p%d.axpkg" % self.n), **kw)

    def built(self, files, links=()):
        """A valid package from W10's builder: files {rel: (bytes, mode)}, links {rel: target}."""
        self.n += 1
        src = os.path.join(self.tmp, "src%d" % self.n)
        os.makedirs(os.path.join(src, "root"))
        with open(os.path.join(src, "AXINFO"), "w") as f:
            f.write(INFO.format(name="built", version="1.0-1", size=sum(len(d) for d, _m in files.values())))
        for rel, (data, mode) in files.items():
            pp = os.path.join(src, "root", rel)
            os.makedirs(os.path.dirname(pp), exist_ok=True)
            with open(pp, "wb") as f:
                f.write(data)
            os.chmod(pp, mode)
        for rel, tgt in links:
            pp = os.path.join(src, "root", rel)
            os.makedirs(os.path.dirname(pp), exist_ok=True)
            os.symlink(tgt, pp)
        out = os.path.join(self.tmp, "out%d" % self.n)
        os.makedirs(out)
        return self.axpkg.build(src, out)

    def install(self, manifest, suffix=""):
        for e in manifest.order():
            self.axstage.place(self.root, manifest.stagedir, e, self.undo, suffix)

    def tree(self, base=None):
        """Everything under root except var/lib/ax: {rel: ('f', sha, mode) | ('d',) | ('l', target)}."""
        base = base or self.root
        out = {}
        for d, ds, fs in os.walk(base):
            for n in ds + fs:
                pp = os.path.join(d, n)
                r = os.path.relpath(pp, base)
                if base == self.root and (r in (".ax-root", "var", "var/lib") or r.startswith("var/lib/ax")):
                    continue
                if os.path.islink(pp):
                    out[r] = ("l", os.readlink(pp))
                elif os.path.isdir(pp):
                    out[r] = ("d",)
                else:
                    with open(pp, "rb") as f:
                        out[r] = ("f", _sha(f.read()), os.stat(pp).st_mode & 0o7777)
        return out

    def staging_left(self):
        d = os.path.join(self.root, "var/lib/ax/staging")
        return os.listdir(d)


class MaliciousPaths(StageBase):
    """FORMAT 1.3 / TRANSACTIONS phase 6: unsafe members are rejected and nothing escapes.
    axpkg.verify runs first inside extract, so E_VERIFY is as acceptable as E_PATH here;
    what matters: a StageError (not another exception), nothing written, staging removed."""

    CASES = {
        "dotdot": Member("../escape", b"x"),
        "dotdot_mid": Member("usr/../../escape", b"x"),
        "absolute": Member("/abs/escape", b"x"),     # data//abs/escape
        "dot_component": Member("usr/./bin/x", b"x"),
        "empty_component": Member("usr//bin/x", b"x"),
        "backslash": Member("usr\\bin\\x", b"x"),
        # NUL in a name cannot be written with tarfile (ustar truncates at NUL); not tested here.
        "reserved_axnew": Member("etc/a.conf.axnew", b"x"),
        "reserved_axsave": Member("etc/a.conf.axsave", b"x"),
        "reserved_axorig": Member("etc/a.conf.axorig", b"x"),
        "chardev": Member("dev/null", kind="c"),
        "fifo": Member("run/f", kind="p"),
        "hardlink_outside": Member("usr/bin/l", kind="h", target="/etc/passwd"),
        "symlink_escape": Member("usr/lnk", kind="l", target="../../../outside"),
        "symlink_absolute": Member("usr/lnk", kind="l", target="/etc/passwd"),
    }

    def test_rejected_and_nothing_written(self):
        for label, m in self.CASES.items():
            with self.subTest(label):
                before = self.tree()
                arc = self.pkg(members=[Member("usr/bin/ok", b"ok"), m])
                sd = self.stagedir()
                with self.assertRaises(self.axstage.StageError) as cm:
                    self.axstage.extract(arc, sd, self.root)
                self.assertIn(cm.exception.code, ("E_PATH", "E_VERIFY"), cm.exception)
                self.assertEqual(before, self.tree(), "root changed after a rejected archive")
                self.assertFalse(os.path.exists(sd), "stagedir left behind after failed extract")
                self.assertEqual(os.listdir(self.outside), [])
                self.assertFalse(os.path.lexists(os.path.join(self.tmp, "escape")))
                self.assertFalse(os.path.lexists(os.path.join(self.tmp, "root-escape")))

    def test_missing_axfiles_or_unknown_top_member_rejected(self):
        for label, kw in (("no_axfiles", dict(manifest=False)),
                          ("unknown_top", dict(extra_top=[("evil", b"x")]))):
            with self.subTest(label):
                arc = self.pkg(members=[Member("usr/bin/ok", b"ok")], **kw)
                with self.assertRaises(self.axstage.StageError):
                    self.axstage.extract(arc, self.stagedir(), self.root)

    def test_not_an_ax_root_and_host_root_refused(self):
        arc = self.built({"usr/bin/ok": (b"ok", 0o755)})
        bare = os.path.join(self.tmp, "bare")
        os.makedirs(bare)
        for label, root in (("no_marker", bare), ("host_root", "/")):
            with self.subTest(label):
                with self.assertRaises(self.axstage.StageError) as cm:
                    self.axstage.extract(arc, os.path.join(bare, "stage"), root)
                self.assertEqual(cm.exception.code, "E_PATH")
        self.assertEqual(os.listdir(bare), [])

    def test_weak_markers_refused(self):
        arc = self.built({"usr/bin/ok": (b"ok", 0o755)})
        for label in ("empty", "wrong_magic", "symlink"):
            with self.subTest(label):
                r = os.path.join(self.tmp, "r-" + label)
                os.makedirs(r)
                mk = os.path.join(r, ".ax-root")
                if label == "empty":
                    open(mk, "w").close()
                elif label == "wrong_magic":
                    with open(mk, "w") as f:
                        f.write("hello\n")
                else:
                    real = os.path.join(self.tmp, "real-marker")
                    with open(real, "w") as f:
                        f.write("axiovarn-ax-root 1\n")
                    os.symlink(real, mk)
                with self.assertRaises(self.axstage.StageError) as cm:
                    self.axstage.extract(arc, os.path.join(r, "stage"), r)
                self.assertEqual(cm.exception.code, "E_PATH")
                self.assertEqual(sorted(os.listdir(r)), [".ax-root"])

    def test_planted_symlink_in_root_is_not_followed(self):
        # a symlink already in the root (not from the package) must not be written through
        os.symlink(self.outside, os.path.join(self.root, "usr"))
        arc = self.built({"usr/bin/ok": (b"ok", 0o755)})
        m = self.axstage.extract(arc, self.stagedir(), self.root)
        with self.assertRaises(self.axstage.StageError) as cm:
            self.install(m)
        # E_PATH (symlink in a destination path) or E_PLACE (a non-directory is in the way): both refuse
        self.assertIn(cm.exception.code, ("E_PATH", "E_PLACE"))
        self.assertEqual(os.listdir(self.outside), [], "wrote through a symlink in the destination path")

    def test_planted_symlink_for_the_file_itself_is_not_followed(self):
        os.makedirs(os.path.join(self.root, "usr/bin"))
        victim = os.path.join(self.outside, "victim")
        with open(victim, "w") as f:
            f.write("keep")
        os.symlink(victim, os.path.join(self.root, "usr/bin/ok"))
        arc = self.built({"usr/bin/ok": (b"ok", 0o755)})
        m = self.axstage.extract(arc, self.stagedir(), self.root)
        try:
            self.install(m)
        except self.axstage.StageError:
            pass
        with open(victim) as f:
            self.assertEqual(f.read(), "keep", "wrote through a symlink at the final component")


class PlaceAndUndo(StageBase):
    def test_extract_place_content_and_modes(self):
        arc = self.built({"usr/bin/hello": (b"#!/bin/sh\necho hi\n", 0o755),
                          "usr/share/doc/hello/README": (b"readme\n", 0o644)}, links=[("usr/bin/hi", "hello")])
        m = self.axstage.extract(arc, self.stagedir(), self.root)
        self.assertEqual(m.info["Name"] if "Name" in m.info else m.info.get("name"), "built")
        self.assertEqual(self.tree(), {}, "extract must not touch the live root")
        self.install(m)
        t = self.tree()
        self.assertEqual(t["usr/bin/hello"][1:], (_sha(b"#!/bin/sh\necho hi\n"), 0o755))
        self.assertEqual(t["usr/share/doc/hello/README"][1:], (_sha(b"readme\n"), 0o644))
        self.assertEqual(t["usr/bin/hi"], ("l", "hello"))
        self.assertEqual(os.listdir(os.path.join(self.root, "usr/bin")).count(".axtmp"), 0)
        leftovers = [n for d, _ds, fs in os.walk(self.root) for n in fs if n.startswith(".axtmp")]
        self.assertEqual(leftovers, [], "temp files left after placing")

    def test_undo_place_restores_old_and_removes_new(self):
        old = self.built({"usr/bin/tool": (b"OLD", 0o755)})
        m0 = self.axstage.extract(old, self.stagedir(), self.root)
        self.install(m0)
        base = self.tree()
        undo = os.path.join(self.root, "var/lib/ax/snapshots/t2/undo")
        new = self.built({"usr/bin/tool": (b"NEW!", 0o755), "usr/lib/newdir/f": (b"n", 0o644)})
        m1 = self.axstage.extract(new, self.stagedir(), self.root)
        for e in m1.order():
            self.axstage.place(self.root, m1.stagedir, e, undo)
        self.assertEqual(self.tree()["usr/bin/tool"][1], _sha(b"NEW!"))
        for e in reversed(m1.order()):
            self.axstage.undo_place(self.root, e.rel, undo)
        self.assertEqual(base, self.tree(), "undo_place did not restore the previous state")
        for e in reversed(m1.order()):           # idempotent: a crash may repeat the rollback
            self.axstage.undo_place(self.root, e.rel, undo)
        self.assertEqual(base, self.tree())

    def test_undo_place_does_not_delete_a_file_that_was_never_placed(self):
        # the W05 rollback bug in axstage terms: undo of a step that never ran must keep the live file
        arc = self.built({"usr/bin/tool": (b"OLD", 0o755)})
        m = self.axstage.extract(arc, self.stagedir(), self.root)
        self.install(m)
        base = self.tree()
        undo = os.path.join(self.root, "var/lib/ax/snapshots/t3/undo")
        os.makedirs(undo)
        self.axstage.undo_place(self.root, "usr/bin/tool", undo)
        self.assertEqual(base, self.tree(), "undo_place deleted a file this transaction never touched")

    def test_unplace_removed_modified_and_undo(self):
        arc = self.built({"usr/bin/tool": (b"ORIG", 0o755)})
        m = self.axstage.extract(arc, self.stagedir(), self.root)
        self.install(m)
        pp = os.path.join(self.root, "usr/bin/tool")
        with open(pp, "w") as f:
            f.write("USER EDIT")
        undo = os.path.join(self.root, "var/lib/ax/snapshots/t4/undo")
        r = self.axstage.unplace(self.root, "usr/bin/tool", undo, expect_sha256=_sha(b"ORIG"))
        self.assertIn(r, ("removed-modified", "kept"))
        if r == "removed-modified":
            self.assertFalse(os.path.lexists(pp))
            self.axstage.undo_unplace(self.root, "usr/bin/tool", undo)
            with open(pp) as f:
                self.assertEqual(f.read(), "USER EDIT", "user's modified file not restored")
        else:
            with open(pp) as f:
                self.assertEqual(f.read(), "USER EDIT")

    def test_sigkill_mid_write_then_sweep_and_undo(self):
        arc = self.built({"usr/bin/tool": (b"NEWDATA" * 1000, 0o755)})
        m = self.axstage.extract(arc, self.stagedir(), self.root)
        for e in m.order():
            if e.kind == "d":
                self.axstage.place(self.root, m.stagedir, e, self.undo)
        base = self.tree()
        code = (
            "import os, signal, sys\n"
            "sys.path.insert(0, %r)\n"
            "import axstage as S\n"
            "def die(src, pfd, tmp, *a):\n"
            "    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600, dir_fd=pfd)\n"
            "    os.write(fd, b'half')\n"
            "    os.kill(os.getpid(), signal.SIGKILL)\n"
            "S._copy_to_temp = die\n"
            "m = S.load_manifest(%r)\n"
            "e = [x for x in m.files if x.rel == 'usr/bin/tool'][0]\n"
            "S.place(%r, %r, e, %r)\n" % (axtest.TOOLS, m.stagedir, self.root, m.stagedir, self.undo))
        p = subprocess.run([sys.executable, "-I", "-c", code])
        self.assertEqual(p.returncode, -9, "child must die by SIGKILL (no core-dumping signals)")
        self.assertNotEqual(base, self.tree(), "expected a leftover temp file")
        removed = self.axstage.sweep(self.root)
        self.assertEqual(len(removed), 1)
        self.assertTrue(removed[0].startswith("usr/bin/.axtmp-"), removed)
        self.axstage.undo_place(self.root, "usr/bin/tool", self.undo)
        self.assertEqual(base, self.tree(), "sweep plus undo did not restore the pre-place state")
        self.assertEqual(self.axstage.sweep(self.root), [], "sweep is idempotent")

    def test_unplace_missing_file_is_noop(self):
        undo = os.path.join(self.root, "var/lib/ax/snapshots/t5/undo")
        self.assertEqual(self.axstage.unplace(self.root, "usr/bin/nothing", undo), "missing")

    def test_place_over_a_directory_is_refused(self):
        os.makedirs(os.path.join(self.root, "usr/bin/tool"))
        arc = self.built({"usr/bin/tool": (b"x", 0o755)})
        m = self.axstage.extract(arc, self.stagedir(), self.root)
        with self.assertRaises(self.axstage.StageError) as cm:
            self.install(m)
        self.assertEqual(cm.exception.code, "E_PLACE")
        self.assertTrue(os.path.isdir(os.path.join(self.root, "usr/bin/tool")))

    def test_tampered_payload_detected_before_placing(self):
        arc = self.built({"usr/bin/tool": (b"ORIGINAL", 0o755)})
        bad = os.path.join(self.tmp, "bad.axpkg")
        with tarfile.open(arc, "r:xz") as src, tarfile.open(bad, "w:xz", format=tarfile.PAX_FORMAT) as dst:
            for mem in src:
                data = src.extractfile(mem).read() if mem.isreg() else None
                if mem.name == "data/usr/bin/tool":
                    data = b"TAMPERED"          # same size, different content
                dst.addfile(mem, io.BytesIO(data) if data is not None else None)
        with self.assertRaises(self.axstage.StageError) as cm:
            self.axstage.extract(bad, self.stagedir(), self.root)
        self.assertEqual(cm.exception.code, "E_VERIFY")
        self.assertEqual(self.tree(), {})


# ---------------------------------------------------------------- axtxn (W05)
# Backend written here, independent of W05's own test fake. The contract is the Backend section of
# the tools/ax/axtxn.py docstring. Payload files hold "<pkg> <version>" so replacement is visible.

import fcntl
import json
import subprocess
import sys

# Commit-phase journal step names (axtxn docstring, W05 e228e5d4 and later) in the order they must run:
# files placed (config copy-asides first), then removed files, then hook copies, then database records.
# An unknown step name raises KeyError on purpose, so a new step type forces a decision here.
STEP_RANK = {"aside": 0, "place": 0, "unplace": 1, "hooks_put": 2, "hooks_del": 2, "dbput": 3, "dbdel": 3}

PHASES = ["lock", "plan", "download", "verify", "snapshot", "stage", "commit", "post", "unlock"]


class FakeBackend(object):
    def __init__(self, root, catalog):
        """catalog: {name: {version: [rel, ...]}} ; plan installs the highest-listed version."""
        self.root, self.catalog = root, catalog
        self.db, self.dbf = {}, {}
        self.verify_result = (True, None, None, "signed")
        self.versions = {}      # name -> version to plan (default: last in catalog)

    # planning / fetching / verifying / staging
    def plan(self, op, targets):
        out = []
        for t in targets:
            name = t.split("=")[0]
            if op == "remove":
                out.append(dict(name=name, version=(self.db.get(name) or {}).get("version", "0"),
                                action="remove"))
                continue
            ver = self.versions.get(name) or list(self.catalog[name])[-1]
            out.append(dict(name=name, version=ver, archive="%s-%s" % (name, ver), sha256="0" * 64,
                            repo="r", channel="stable", reason="explicit", action="install"))
        return out

    def fetch(self, it):
        return it["archive"]

    def verify(self, it, path):
        return self.verify_result

    def extract(self, it, path, sd):
        rels = self.catalog[it["name"]][it["version"]]
        return {"info": {"name": it["name"], "version": it["version"]},
                "files": [dict(rel=r, kind="f", mode=0o644, sha256="x", config=False) for r in rels]}

    # database
    def owner_of(self, rel):
        for n, fs in self.dbf.items():
            if rel in [f[0] for f in fs]:
                return n

    def get(self, n):
        return self.db.get(n)

    def files(self, n):
        return self.dbf.get(n, [])

    def db_prev(self, n):
        return ({"info": self.db[n], "files": [list(f) for f in self.dbf[n]]} if n in self.db else None)

    def db_put(self, n, man, item, txn):
        self.db[n] = dict(man["info"], reason=item.get("reason", "explicit"))
        self.dbf[n] = [(f["rel"], f["sha256"], f["mode"]) for f in man["files"]]

    def db_restore(self, n, prev):
        self.db[n] = prev["info"]
        self.dbf[n] = [tuple(f) for f in prev["files"]]

    def db_delete(self, n):
        self.db.pop(n, None)
        self.dbf.pop(n, None)

    # file placement (replaced files go to undo first)
    def _p(self, rel):
        return os.path.join(self.root, rel)

    def _u(self, undo, rel):
        return os.path.join(undo, rel.replace("/", "__"))

    def place(self, e, sd, undo):
        p = self._p(e["rel"])
        os.makedirs(os.path.dirname(p), exist_ok=True)
        if os.path.lexists(p):
            os.makedirs(undo, exist_ok=True)
            os.replace(p, self._u(undo, e["rel"]))
        pkg = [n for n in self.catalog if e["rel"] in sum(self.catalog[n].values(), [])][0]
        with open(p, "w") as f:
            f.write("%s %s" % (pkg, self.cur))

    def unplace(self, rel, undo):
        p = self._p(rel)
        if os.path.lexists(p):
            os.makedirs(undo, exist_ok=True)
            os.replace(p, self._u(undo, rel))

    def undo_place(self, rel, undo):
        p, u = self._p(rel), self._u(undo, rel)
        if os.path.lexists(p):
            os.unlink(p)
        if os.path.lexists(u):
            os.replace(u, p)

    def undo_unplace(self, rel, undo):
        u = self._u(undo, rel)
        if os.path.lexists(u):
            os.makedirs(os.path.dirname(self._p(rel)), exist_ok=True)
            os.replace(u, self._p(rel))


class TxnBase(unittest.TestCase):
    CATALOG = {
        "a": {"1": ["usr/bin/a", "usr/share/a/old"], "2": ["usr/bin/a", "usr/share/a/new"]},
        "b": {"1": ["usr/bin/b", "etc/b.conf"]},
        "c": {"1": ["usr/bin/a"]},            # collides with a's file
    }

    def setUp(self):
        self.axtxn = axtest.load_tool("axtxn")
        self.axlog = axtest.load_tool("axlog")
        self.tmp = mktemp("txn-")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.root = os.path.join(self.tmp, "root")
        os.makedirs(self.root)
        self.b = FakeBackend(self.root, self.CATALOG)
        self.paths = self.axtxn.paths(self.root)

    def run_txn(self, op, targets, version=None, **kw):
        if version:
            self.b.versions.update(version)
        self.b.cur = (version or {}).get(targets[0].split("=")[0], "1")
        kw.setdefault("fsync", False)
        return self.axtxn.Txn(self.root, op, targets, self.b, **kw).run()

    def state(self):
        files = {}
        for d, _ds, fs in os.walk(self.root):
            if os.path.relpath(d, self.root).startswith(os.path.join("var")):
                continue
            for n in fs:
                p = os.path.join(d, n)
                with open(p) as f:
                    files[os.path.relpath(p, self.root)] = f.read()
        return {"files": files, "db": json.dumps(self.b.db, sort_keys=True),
                "dbf": json.dumps(self.b.dbf, sort_keys=True)}

    def records(self):
        if not os.path.exists(self.paths["log"]):
            return []
        return list(self.axlog.read_log(self.paths["log"]))

    def journals(self):
        jd = self.paths["journal"]
        out = []
        for n in sorted(os.listdir(jd)) if os.path.isdir(jd) else []:
            if n.endswith(".json"):
                with open(os.path.join(jd, n)) as f:
                    out.append(json.load(f))
        return out

    def assertLogPaired(self):
        recs = self.records()
        begins = [r["txn"] for r in recs if r["event"] == "txn.begin"]
        ends = [r["txn"] for r in recs if r["event"] == "txn.end"]
        self.assertEqual(sorted(begins), sorted(ends), "txn.begin and txn.end do not pair up")
        self.assertEqual(self.axlog.validate_file(self.paths["log"]), [])

    def assertNoStaging(self):
        sd = self.paths["staging"]
        self.assertEqual(os.listdir(sd) if os.path.isdir(sd) else [], [], "staging left behind")


class TxnPhasesAndJournal(TxnBase):
    def test_phase_order_and_events(self):
        r = self.run_txn("install", ["a"])
        self.assertEqual((r.result, r.exit), ("ok", 0))
        recs = self.records()
        ev = [x["event"] for x in recs]
        self.assertEqual(ev[0], "txn.begin")
        self.assertEqual(ev[-1], "txn.end")
        self.assertEqual([x["phase"] for x in recs if x["event"] == "txn.phase"], PHASES)
        order = ["txn.plan", "pkg.download", "pkg.verify", "pkg.install", "txn.commit", "txn.end"]
        idx = [ev.index(e) for e in order]
        self.assertEqual(idx, sorted(idx), "events out of order: %r" % ev)
        self.assertEqual([x for x in recs if x["event"] == "txn.end"][0]["result"], "ok")
        self.assertLogPaired()
        self.assertNoStaging()

    def test_journal_contents_after_ok(self):
        r = self.run_txn("install", ["a"])
        (j,) = self.journals()
        self.assertEqual((j["txn"], j["op"], j["targets"], j["state"], j["result"], j["phase"]),
                         (r.txn, "install", ["a"], "done", "ok", "unlock"))
        ops = [s["op"] for s in j["steps"]]
        self.assertEqual(ops, ["place", "place", "dbput"])
        self.assertTrue(all(s["done"] for s in j["steps"]))
        self.assertEqual([s["i"] for s in j["steps"]], list(range(len(ops))))
        self.assertIsNone(j["steps"][-1]["prev"], "no previous db record on a fresh install")

    def test_upgrade_step_order_and_prev(self):
        self.run_txn("install", ["a"], version={"a": "1"})
        r = self.run_txn("upgrade", ["a"], version={"a": "2"})
        self.assertEqual(r.result, "ok")
        j = [x for x in self.journals() if x["txn"] == r.txn][0]
        ops = [s["op"] for s in j["steps"]]
        self.assertEqual(ops, sorted(ops, key=STEP_RANK.__getitem__),
                         "commit order must be place, then unplace, then database steps")
        self.assertIn("unplace", ops)           # usr/share/a/old only in the old version
        self.assertNotIn("usr/share/a/old", self.state()["files"])
        self.assertEqual(self.state()["files"]["usr/bin/a"], "a 2")
        self.assertEqual(j["steps"][-1]["prev"]["info"]["version"], "1")

    def test_dry_run_changes_nothing(self):
        before = self.state()
        r = self.run_txn("install", ["a"], dry_run=True)
        self.assertEqual((r.result, r.exit), ("ok", 0))
        self.assertEqual(before, self.state())
        self.assertNotIn("txn.commit", [x["event"] for x in self.records()])
        self.assertLogPaired()

    def test_install_remove_returns_to_start(self):
        before = self.state()
        self.run_txn("install", ["a", "b"])
        self.assertNotEqual(before, self.state())
        r = self.run_txn("remove", ["a", "b"])
        self.assertEqual(r.result, "ok")
        self.assertEqual(before, self.state())
        self.assertLogPaired()


class TxnFailureAndRollback(TxnBase):
    def test_failure_before_commit_leaves_system_untouched(self):
        self.run_txn("install", ["b"])
        for phase in ("plan", "download", "verify", "snapshot", "stage"):
            with self.subTest(phase):
                before = self.state()
                r = self.run_txn("install", ["a"], fail_at=phase)
                self.assertEqual(r.result, "failed", r)
                self.assertEqual(r.exit, 1)
                self.assertEqual(before, self.state())
                self.assertNoStaging()
                self.assertEqual(self.journals()[-1]["state"], "done")
                end = [x for x in self.records() if x["event"] == "txn.end"][-1]
                self.assertEqual(end["result"], "failed")
        self.assertLogPaired()

    def fresh_base(self):
        """Reset root, db and journals, then install a 1 (so each sweep step starts clean)."""
        shutil.rmtree(self.root)
        os.makedirs(self.root)
        self.b.db.clear()
        self.b.dbf.clear()
        r = self.run_txn("install", ["a"], version={"a": "1"})
        self.assertEqual(r.result, "ok")
        return self.state()

    def test_rollback_at_every_commit_step(self):
        n, steps = 0, None
        while True:
            base = self.fresh_base()
            r = self.run_txn("upgrade", ["a"], version={"a": "2"}, fail_at="commit:%d" % n)
            if r.result == "ok":      # n is past the last step: injection never fired
                break
            with self.subTest(step=n):
                self.assertEqual(r.result, "rolled_back", r)
                self.assertEqual(base, self.state(), "state not restored after failure at step %d" % n)
                ev = [x["event"] for x in self.records() if x["txn"] == r.txn]
                self.assertIn("rollback.begin", ev)
                self.assertIn("rollback.end", ev)
                self.assertEqual(ev[-1], "txn.end")
                self.assertNoStaging()
            n += 1
            self.assertLess(n, 20, "failure injection never reaches the end of the commit")
        self.assertGreaterEqual(n, 3, "expected at least place, unplace and db steps")
        self.assertEqual(self.state()["files"]["usr/bin/a"], "a 2")

    def test_rollback_of_fresh_install_removes_created_files(self):
        before = self.state()
        r = self.run_txn("install", ["b"], fail_at="commit:2")
        self.assertEqual(r.result, "rolled_back")
        self.assertEqual(before, self.state())
        self.assertFalse(os.path.exists(os.path.join(self.root, "etc/b.conf")))

    def test_rollback_of_remove(self):
        self.run_txn("install", ["a", "b"])
        base = self.state()
        r = self.run_txn("remove", ["a"], fail_at="commit:1")
        self.assertEqual(r.result, "rolled_back")
        self.assertEqual(base, self.state())

    def test_verify_failure_exit_4_and_nothing_changed(self):
        for code in ("E_VERIFY", "E_TRUST"):
            with self.subTest(code):
                before = self.state()
                self.b.verify_result = (False, code, "bad", "signed")
                r = self.run_txn("install", ["a", "b"])
                self.assertEqual((r.result, r.code, r.exit), ("failed", code, 4))
                self.assertEqual(before, self.state())
                self.assertNoStaging()
        self.assertLogPaired()

    def test_sandbox_refusal_exit_5(self):
        class Refusing(FakeBackend):
            def place(self, e, sd, undo):
                err = RuntimeError("path escapes root")
                err.code = "E_SANDBOX"
                raise err
        self.b = Refusing(self.root, self.CATALOG)
        before = self.state()
        r = self.run_txn("install", ["a"])
        self.assertEqual(r.exit, 5, r)
        self.assertEqual(r.code, "E_SANDBOX")
        self.assertEqual(before, self.state())


class TxnConflictAndLock(TxnBase):
    def test_owned_file_conflict_aborts_before_commit(self):
        self.run_txn("install", ["a"], version={"a": "1"})
        before = self.state()
        r = self.run_txn("install", ["c"])
        self.assertEqual((r.result, r.code), ("failed", "E_CONFLICT"), r)
        self.assertEqual(before, self.state())
        mine = [x["event"] for x in self.records() if x["txn"] == r.txn]
        self.assertNotIn("txn.commit", mine)
        self.assertEqual(mine[-1], "txn.end")
        self.assertNoStaging()
        self.assertEqual(self.state()["files"]["usr/bin/a"], "a 1")

    def test_conflict_between_two_targets_of_one_transaction(self):
        before = self.state()
        r = self.run_txn("install", ["a", "c"])
        self.assertEqual((r.result, r.code), ("failed", "E_CONFLICT"), r)
        self.assertEqual(before, self.state())

    def test_replacing_own_files_is_not_a_conflict(self):
        self.run_txn("install", ["a"], version={"a": "1"})
        r = self.run_txn("install", ["a"], version={"a": "2"})
        self.assertEqual(r.result, "ok", r)

    def test_lock_held_in_process_exit_3(self):
        os.makedirs(os.path.dirname(self.paths["lock"]))
        fd = os.open(self.paths["lock"], os.O_RDWR | os.O_CREAT)
        fcntl.flock(fd, fcntl.LOCK_EX)
        try:
            before = self.state()
            r = self.run_txn("install", ["a"])
        finally:
            os.close(fd)
        self.assertEqual((r.result, r.code, r.exit), ("failed", "E_LOCK", 3), r)
        self.assertEqual(before, self.state())
        self.assertLogPaired()
        r2 = self.run_txn("install", ["a"])      # lock released: works again
        self.assertEqual(r2.result, "ok")

    def test_lock_held_by_another_process_exit_3(self):
        os.makedirs(os.path.dirname(self.paths["lock"]))
        holder = subprocess.Popen(
            [sys.executable, "-I", "-c",
             "import fcntl,os,sys\nfd=os.open(sys.argv[1],os.O_RDWR|os.O_CREAT)\n"
             "fcntl.flock(fd,fcntl.LOCK_EX)\nprint('held',flush=True)\nsys.stdin.read()",
             self.paths["lock"]], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        try:
            self.assertEqual(holder.stdout.readline().strip(), "held")
            r = self.run_txn("install", ["a"])
            self.assertEqual((r.code, r.exit), ("E_LOCK", 3), r)
            self.assertEqual(self.state()["files"], {})
        finally:
            holder.stdin.close()     # EOF ends the holder normally; no signals involved
            holder.wait(timeout=10)
            holder.stdout.close()
        self.assertEqual(self.run_txn("install", ["a"]).result, "ok")

    def test_lock_is_released_after_failure(self):
        self.run_txn("install", ["a"], fail_at="commit:0")
        fd = os.open(self.paths["lock"], os.O_RDWR)
        try:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)      # must not raise
        finally:
            os.close(fd)



# ---------------------------------------------------------------- sweep hook (axtxn calls the backend's sweep())

class SweepBackend(FakeBackend):
    """FakeBackend plus the optional sweep() hook; delegates to axstage.sweep when asked."""

    def __init__(self, root, catalog, lock_path, journal_dir, real=None):
        FakeBackend.__init__(self, root, catalog)
        self.calls, self.real = [], real
        self.lock_path, self.journal_dir = lock_path, journal_dir

    def sweep(self):
        held = False
        fd = os.open(self.lock_path, os.O_RDWR)
        try:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            held = True                     # someone else (the Txn) holds the lock: what we want
        finally:
            os.close(fd)
        jd = self.journal_dir
        self.calls.append({"lock_held": held,
                           "journals": len([n for n in os.listdir(jd) if n.endswith(".json")]) if os.path.isdir(jd) else 0})
        return self.real.sweep(self.root) if self.real else []


class TxnSweep(TxnBase):
    def setUp(self):
        TxnBase.setUp(self)
        self.axstage = axtest.load_tool("axstage")
        self.axsandbox = axtest.load_tool("axsandbox")
        shutil.rmtree(self.root)
        self.axsandbox.init_root(self.root)
        self.b = SweepBackend(self.root, self.CATALOG, self.paths["lock"], self.paths["journal"],
                              real=self.axstage)

    def leave_killed_temp(self):
        """A real axstage.place killed by SIGKILL mid-write: leaves .axtmp-* and a tmpdirs.log entry."""
        arc = build_axpkg(os.path.join(self.tmp, "k.axpkg"), members=[Member("usr", kind="d", mode=0o755),
                          Member("usr/bin", kind="d", mode=0o755), Member("usr/bin/k", b"K" * 5000, mode=0o755)])
        sd = os.path.join(self.root, "var/lib/ax/staging/k")
        undo = os.path.join(self.root, "var/lib/ax/snapshots/k/undo")
        m = self.axstage.extract(arc, sd, self.root)
        for e in m.order():
            if e.kind == "d":
                self.axstage.place(self.root, sd, e, undo)
        code = (
            "import os, signal, sys\n"
            "sys.path.insert(0, %r)\n"
            "import axstage as S\n"
            "def die(src, pfd, tmp, *a):\n"
            "    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600, dir_fd=pfd)\n"
            "    os.write(fd, b'half')\n"
            "    os.kill(os.getpid(), signal.SIGKILL)\n"
            "S._copy_to_temp = die\n"
            "m = S.load_manifest(%r)\n"
            "e = [x for x in m.files if x.rel == 'usr/bin/k'][0]\n"
            "S.place(%r, %r, e, %r)\n" % (axtest.TOOLS, sd, self.root, sd, undo))
        p = subprocess.run([sys.executable, "-I", "-c", code])
        self.assertEqual(p.returncode, -9)
        self.assertEqual(len(self.stray()), 1, "setup: expected exactly one leftover temp file")

    def stray(self):
        return [os.path.join(d, n) for d, _ds, fs in os.walk(self.root) for n in fs if n.startswith(".axtmp-")]

    def test_sweep_called_under_lock_before_journal(self):
        r = self.run_txn("install", ["a"])
        self.assertEqual(r.result, "ok")
        self.assertGreaterEqual(len(self.b.calls), 1)       # run() and its recover() may both sweep
        for c in self.b.calls:
            self.assertTrue(c["lock_held"], "sweep ran without the ax lock")
            self.assertEqual(c["journals"], 0, "sweep must run before this txn's journal is written")

    def test_killed_place_leaves_no_temp_after_next_mutating_run(self):
        self.leave_killed_temp()
        r = self.run_txn("install", ["a"])
        self.assertEqual(r.result, "ok", r)
        self.assertEqual(self.stray(), [], "leftover .axtmp-* survived the next mutating transaction")

    def test_killed_place_leaves_no_temp_after_recover(self):
        self.leave_killed_temp()
        self.axtxn.recover(self.root, self.b)
        self.assertEqual(self.stray(), [], "leftover .axtmp-* survived recover()")
        self.assertGreaterEqual(len(self.b.calls), 1)
        self.assertTrue(self.b.calls[0]["lock_held"])


# ---------------------------------------------------------------- the `ax` CLI (axclient, W06)

import axfixture


@unittest.skipUnless(shutil.which("openssl"), "openssl CLI not available (throwaway signing key)")
class CliCases(unittest.TestCase):
    def setUp(self):
        axtest.load_tool("axclient")
        self.axlog = axtest.load_tool("axlog")
        self.fx = axfixture.Fixture(tmp=mktemp("cli-"))
        self.addCleanup(self.fx.cleanup)
        self.fx.publish([("hello", "1.0-1")])
        self.root = self.fx.root
        self.ax("init")

    def ax(self, *args, root=True, repo=True, env=None):
        a = (["--root", self.root] if root else []) + list(args)
        if repo and args and args[0] in ("install", "upgrade"):
            a += ["--repo", self.fx.base, "--keyring", self.fx.keyring]
        return self.fx.run_ax(*a) if env is None else self.fx.run_ax(*a, env=env)

    def path(self, rel):
        return os.path.join(self.root, rel)

    def log(self):
        return list(self.axlog.read_log(os.path.join(self.root, "var/log/ax/ax.jsonl")))

    def journals(self):
        jd = self.path("var/lib/ax/journal")
        out = []
        for n in sorted(os.listdir(jd)) if os.path.isdir(jd) else []:
            if n.endswith(".json"):
                with open(os.path.join(jd, n)) as f:
                    out.append(json.load(f))
        return out

    def test_install_files_journal_and_log(self):
        r = self.ax("install", "hello")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue(os.path.isfile(self.path("usr/bin/hello")))
        self.assertTrue(os.access(self.path("usr/bin/hello"), os.X_OK))
        self.assertTrue(os.path.isfile(self.path("etc/hello.conf")))
        r = self.ax("list")
        self.assertEqual((r.returncode, r.stdout.split()[:2]), (0, ["hello", "1.0-1"]))
        js = self.journals()
        self.assertEqual(len(js), 1)
        j = js[0]
        self.assertEqual((j["op"], j["state"], j["result"], j["phase"]), ("install", "done", "ok", "unlock"))
        self.assertEqual(j["targets"], ["hello"])
        ops = [x["op"] for x in j["steps"]]
        self.assertEqual(ops[-1], "dbput")
        self.assertEqual(ops, sorted(ops, key=STEP_RANK.__getitem__))
        self.assertTrue(all(x["done"] and x.get("started") for x in j["steps"]), j["steps"])
        recs = self.log()
        self.assertEqual([x["phase"] for x in recs if x["event"] == "txn.phase"], PHASES)
        begins = [x["txn"] for x in recs if x["event"] == "txn.begin"]
        ends = [x["txn"] for x in recs if x["event"] == "txn.end"]
        self.assertEqual(begins, ends)
        self.assertEqual([x for x in recs if x["event"] == "txn.end"][-1]["result"], "ok")
        self.assertEqual(self.axlog.validate_file(os.path.join(self.root, "var/log/ax/ax.jsonl")), [])
        staging = self.path("var/lib/ax/staging")
        self.assertEqual(os.listdir(staging) if os.path.isdir(staging) else [], [])

    def test_upgrade_then_remove(self):
        self.ax("install", "hello")
        self.fx.publish([("hello", "1.1-1")])
        r = self.ax("install", "hello")                  # L12 ruling: install NAME upgrades that package
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.ax("list").stdout.split()[:2], ["hello", "1.1-1"])
        js = self.journals()
        self.assertEqual(len(js), 2)
        self.assertTrue(all(j["state"] == "done" and j["result"] == "ok" and j["steps"] for j in js))
        r = self.ax("install", "hello")                  # already at the newest: ok, still 1.1-1
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.ax("list").stdout.split()[:2], ["hello", "1.1-1"])
        r = self.ax("remove", "hello")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse(os.path.lexists(self.path("usr/bin/hello")))
        self.assertEqual(self.ax("list").stdout.strip(), "")
        recs = self.log()
        self.assertEqual([x["txn"] for x in recs if x["event"] == "txn.begin"],
                         [x["txn"] for x in recs if x["event"] == "txn.end"])

    def test_lock_held_exit_3(self):
        lockp = self.path("var/lib/ax/lock")
        os.makedirs(os.path.dirname(lockp), exist_ok=True)
        fd = os.open(lockp, os.O_RDWR | os.O_CREAT)
        fcntl.flock(fd, fcntl.LOCK_EX)
        try:
            r = self.ax("install", "hello")
        finally:
            os.close(fd)
        self.assertEqual(r.returncode, 3, r.stdout + r.stderr)
        self.assertIn("E_LOCK", r.stderr)
        self.assertFalse(os.path.lexists(self.path("usr/bin/hello")))
        end = [x for x in self.log() if x["event"] == "txn.end"][-1]
        self.assertEqual((end["result"], end["error"]["code"]), ("failed", "E_LOCK"))
        self.assertEqual(self.ax("install", "hello").returncode, 0, "lock must be free again")

    def test_sandbox_refusals_exit_5(self):
        # read-only command on the host root: refused before anything is read or written
        r = self.fx.run_ax("--root", "/", "verify")
        self.assertEqual(r.returncode, 5, r.stdout + r.stderr)
        self.assertIn("E_SANDBOX", r.stderr)
        bare = os.path.join(self.fx.tmp, "bare")
        os.makedirs(bare)
        r = self.ax("install", "hello", root=False) if False else self.fx.run_ax(
            "--root", bare, "install", "hello", "--repo", self.fx.base, "--keyring", self.fx.keyring)
        self.assertEqual(r.returncode, 5, r.stdout + r.stderr)
        self.assertEqual(os.listdir(bare), [], "refused root must stay untouched")

    def test_no_root_is_a_usage_error(self):
        env = dict(self.fx.env)
        env.pop("AX_ROOT", None)
        r = self.fx.run_ax("install", "hello", env=env)
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)

    def test_unsigned_repo_exit_4_nothing_installed(self):
        self.fx.publish([("bad", "1.0-1")], sign=False)
        r = self.ax("install", "bad")
        self.assertEqual(r.returncode, 4, r.stdout + r.stderr)
        self.assertRegex(r.stderr, "E_VERIFY|E_TRUST")
        self.assertFalse(os.path.lexists(self.path("usr/bin/bad")))
        self.assertEqual(self.ax("list").stdout.strip(), "")

    def test_unresolvable_exit_1(self):
        r = self.ax("install", "nosuch")
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn("E_RESOLVE", r.stderr)

    def test_verify_reports_modified_file(self):
        self.ax("install", "hello")
        self.assertEqual(self.ax("verify").returncode, 0)
        with open(self.path("usr/bin/hello"), "a") as f:
            f.write("tampered")
        r = self.ax("verify")
        self.assertEqual(r.returncode, 1)
        self.assertIn("MISMATCH usr/bin/hello", r.stdout)

    def test_upgrade_command(self):
        self.ax("install", "hello")
        self.fx.publish([("hello", "1.1-1")])
        r = self.ax("upgrade")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.ax("list").stdout.split()[:2], ["hello", "1.1-1"])
        self.assertEqual(self.ax("upgrade").returncode, 0)            # nothing newer: still ok

    def test_two_packages_sharing_directories_install_in_one_transaction(self):
        # /usr, /usr/bin and /etc are shared by every package: that is not a file conflict
        self.fx.publish([("app", "1.0-1"), ("lib", "1.0-1")])
        r = self.ax("install", "app", "lib")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        for f in ("usr/bin/app", "usr/bin/lib", "etc/app.conf", "etc/lib.conf"):
            self.assertTrue(os.path.isfile(self.path(f)), f)

    def test_dependency_installed_with_its_dependent(self):
        self.fx.publish([("app", "1.0-1", {"depends": "lib >= 1.0"}), ("lib", "1.0-1")])
        r = self.ax("install", "app")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(sorted(x.split()[0] for x in self.ax("list").stdout.splitlines()), ["app", "lib"])

    def test_list_available(self):
        r = self.ax("list", "--available", "--repo", self.fx.base, "--keyring", self.fx.keyring)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("hello", r.stdout)
        self.assertNotIn("Traceback", r.stderr)

    def test_dry_run_changes_nothing(self):
        r = self.ax("install", "hello", "--dry-run")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse(os.path.lexists(self.path("usr/bin/hello")))
        self.assertEqual(self.ax("list").stdout.strip(), "")


if __name__ == "__main__":
    unittest.main()
