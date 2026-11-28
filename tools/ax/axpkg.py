#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axpkg: build and inspect ax packages (Python 3 stdlib only).

Implements docs/ax/FORMAT.md f1611fc8 (W02): xz pax tar with members, in
order, AXINFO, AXFILES, [AXCONFIG], [scripts/*], data/*.
AXINFO parsing, validation and rendering use tools/ax/axmeta.py (W09).

Usage:
  axpkg.py build SRCDIR [-o OUTDIR]   build a package, print its path
  axpkg.py info PKG                   print AXINFO fields
  axpkg.py list PKG                   print AXFILES manifest lines
  axpkg.py verify PKG                 check the archive against FORMAT.md
  axpkg.py extract PKG DESTDIR        verify, then unpack data/ into DESTDIR

SRCDIR layout: AXINFO (Format, Name, Version, Arch, Summary, License,
Maintainer; BuildDate and InstalledSize are filled in when absent, BuildDate
from SOURCE_DATE_EPOCH if set), root/ (payload), optional AXCONFIG (abs path plus noreplace= and managed= flags;
payload paths ending .axnew .axsave .axorig are rejected) and scripts/ (pre-install, post-install, pre-remove, post-remove,
pre-upgrade, post-upgrade).
Builds are reproducible: sorted entries, uid/gid 0 and root names, mtime =
SOURCE_DATE_EPOCH (default 0).

Output file: <Name>-<Version>-<Arch>.axpkg, epoch colon written as '.'.
Exit codes: 0 success; 1 error or failed verify (message on stderr, FAIL
lines on stdout for verify); 2 usage error (argparse).
Python API: build(srcdir, outdir) -> path, inspect(path) -> (info dict,
manifest lines), verify(path) -> list[str] problems, extract(path, dest),
parse_axinfo(text) -> dict; errors raise AxError.
"""
import argparse
import hashlib
import io
import os
import re
import stat
import sys
import tarfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import axmeta  # noqa: E402

EXT = ".axpkg"
FORMAT = 1
XZ_MAGIC = b"\xfd7zXZ\x00"
HOOKS = ("pre-install", "post-install", "pre-remove", "post-remove",
         "pre-upgrade", "post-upgrade")


class AxError(Exception):
    pass


# ---- AXINFO (parsing, validation and rendering are delegated to axmeta) ----

def _wrap(fn, *a):
    try:
        return fn(*a)
    except axmeta.AxMetaError as e:
        raise AxError("AXINFO: %s" % e)


def _to_dict(pkg):
    """axmeta.Package -> {AXINFO key: str}; list fields joined with ', '."""
    d = {}
    for attr, key in axmeta.KEYS:
        v = getattr(pkg, attr)
        if v:
            d[key] = ", ".join(v) if attr in axmeta.LIST_FIELDS else str(v)
    d.update({k: str(v) for k, v in pkg.extra.items()})
    return d


def _to_pkg(info):
    d = {}
    for k, v in info.items():
        a = axmeta.ATTR_BY_KEY.get(k)
        d[k] = axmeta._split_list(v) if a in axmeta.LIST_FIELDS else v
    return axmeta.Package.from_dict(d)


def parse_axinfo(text, strict=True):
    """Parse AXINFO into {key: str}. Raises AxError."""
    return _to_dict(_wrap(axmeta.parse_axinfo, text, strict))


def check_info(info):
    """Return a list of field problems for an AXINFO dict (via axmeta.validate)."""
    probs = ["AXINFO: %s" % m for m in axmeta.validate(_to_pkg(info))]
    if info.get("Name", "").startswith("ax-"):
        probs.append("AXINFO Name: 'ax-' prefix is reserved")
    return probs


def render_axinfo(info):
    return axmeta.render_axinfo(_to_pkg(info))


# ---- helpers ---------------------------------------------------------------

def safe_path(p):
    """FORMAT.md 1.3: normalized relative payload path."""
    if (not p or p.startswith("/") or "\0" in p or "\\" in p
            or len(p.encode()) > 4096):
        raise AxError("unsafe path %r" % p)
    for c in p.split("/"):
        if c in ("", ".", "..") or len(c.encode()) > 255:
            raise AxError("unsafe path %r" % p)
    if p.endswith(RESERVED_SUFFIXES):
        raise AxError("reserved suffix in path %r" % p)
    return p


RESERVED_SUFFIXES = (".axnew", ".axsave", ".axorig")


def check_axconfig(text, types):
    """FORMAT.md 4 via axmeta.parse_axconfig. types: {installed path: AXFILES
    type}; config paths must be `f` entries. Returns a problem list."""
    try:
        axmeta.parse_axconfig(text, {p for p, t in types.items() if t == "f"})
    except axmeta.AxMetaError as e:
        return [str(e)]
    return []


def esc(p):
    return p.replace("\\", "\\\\").replace("\n", "\\n")


def unesc(p):
    out, i = [], 0
    while i < len(p):
        if p[i] == "\\" and i + 1 < len(p):
            out.append("\n" if p[i + 1] == "n" else p[i + 1])
            i += 2
        else:
            out.append(p[i])
            i += 1
    return "".join(out)


def _sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def _sha_s(s):
    return hashlib.sha256(s.encode()).hexdigest()


def _ti(name, mtime, mode):
    ti = tarfile.TarInfo(name)
    ti.mtime, ti.mode = mtime, mode
    ti.uid = ti.gid = 0
    ti.uname = ti.gname = "root"
    return ti


def _addbytes(tf, name, data, mtime):
    ti = _ti(name, mtime, 0o644)
    ti.size = len(data)
    tf.addfile(ti, io.BytesIO(data))


def _epoch():
    s = os.environ.get("SOURCE_DATE_EPOCH")
    try:
        return int(s) if s else 0
    except ValueError:
        raise AxError("bad SOURCE_DATE_EPOCH %r" % s)


# ---- build -----------------------------------------------------------------

def _scan(srcdir):
    """Return sorted list of manifest entries (dicts) for payload and hooks."""
    ents, inodes = [], {}
    root = os.path.join(srcdir, "root")
    if os.path.isdir(root):
        for dp, dns, fns in os.walk(root):
            for nm in dns + fns:
                ap = os.path.join(dp, nm)
                rel = safe_path(os.path.relpath(ap, root).replace(os.sep, "/"))
                st = os.lstat(ap)
                e = dict(path="/" + rel, member="data/" + rel, ap=ap,
                         mode=stat.S_IMODE(st.st_mode), size=0, target=None)
                if stat.S_ISDIR(st.st_mode):
                    e.update(type="d", sha="-")
                elif stat.S_ISLNK(st.st_mode):
                    t = os.readlink(ap)
                    e.update(type="l", sha=_sha_s(t), target=t)
                elif stat.S_ISREG(st.st_mode):
                    e.update(type="f", size=st.st_size, sha=_sha(ap),
                             ino=(st.st_dev, st.st_ino), nlink=st.st_nlink)
                else:
                    raise AxError("%s: device, fifo and socket are not allowed" % ap)
                ents.append(e)
    sd = os.path.join(srcdir, "scripts")
    if os.path.isdir(sd):
        for nm in sorted(os.listdir(sd)):
            if nm not in HOOKS:
                raise AxError("scripts/%s: not a hook name" % nm)
            ap = os.path.join(sd, nm)
            st = os.stat(ap)
            if not stat.S_ISREG(st.st_mode):
                raise AxError("scripts/%s: not a regular file" % nm)
            with open(ap, "rb") as f:
                if f.read(2) != b"#!":
                    raise AxError("scripts/%s: missing #! line" % nm)
            ents.append(dict(type="f", path="@scripts/" + nm, member="scripts/" + nm,
                             ap=ap, mode=stat.S_IMODE(st.st_mode) | 0o100,
                             size=st.st_size, sha=_sha(ap), target=None))
    ents.sort(key=lambda e: e["path"].encode())
    # hardlinks: later members of one inode link to the first
    for e in ents:
        if e["type"] == "f" and e.get("nlink", 1) > 1:
            first = inodes.setdefault(e["ino"], e)
            if first is not e:
                e.update(type="h", target=first["path"], size=0)
    return ents


def build(srcdir, outdir="."):
    ip = os.path.join(srcdir, "AXINFO")
    if not os.path.isfile(ip):
        raise AxError("%s: no AXINFO" % srcdir)
    with open(ip, encoding="utf-8") as f:
        info = parse_axinfo(f.read())
    info.setdefault("Format", str(FORMAT))
    epoch = _epoch()
    info.setdefault("BuildDate", time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(epoch)))
    ents = _scan(srcdir)
    total = sum(e["size"] for e in ents if e["type"] == "f" and e["path"][0] == "/")
    if "InstalledSize" in info and info["InstalledSize"] != str(total):
        raise AxError("AXINFO InstalledSize %s != payload size %d"
                      % (info["InstalledSize"], total))
    info["InstalledSize"] = str(total)
    probs = check_info(info)
    if probs:
        raise AxError("; ".join(probs))
    lines = []
    for e in ents:
        s = "%s %04o 0:0 %d %s %s" % (e["type"], e["mode"], e["size"], e["sha"], esc(e["path"]))
        if e["type"] in ("l", "h"):
            s += " -> " + esc(e["target"])
        lines.append(s)
    cfg = None
    cp = os.path.join(srcdir, "AXCONFIG")
    if os.path.isfile(cp):
        with open(cp, encoding="utf-8") as f:
            cfg = f.read()
        cp_probs = check_axconfig(cfg, {e["path"]: e["type"] for e in ents})
        if cp_probs:
            raise AxError("; ".join(cp_probs))
    os.makedirs(outdir, exist_ok=True)
    out = os.path.join(outdir, "%s-%s-%s%s" % (
        info["Name"], info["Version"].replace(":", "."), info["Arch"], EXT))
    tmp = out + ".tmp"
    with tarfile.open(tmp, "w:xz", format=tarfile.PAX_FORMAT) as tf:
        _addbytes(tf, "AXINFO", render_axinfo(info).encode(), epoch)
        _addbytes(tf, "AXFILES", ("\n".join(lines) + "\n" if lines else "").encode(), epoch)
        if cfg is not None:
            _addbytes(tf, "AXCONFIG", cfg.encode(), epoch)
        order = ([e for e in ents if e["member"].startswith("scripts/")]
                 + [e for e in ents if e["member"].startswith("data/")])
        for e in order:
            ti = _ti(e["member"], epoch, e["mode"])
            if e["type"] == "d":
                ti.type = tarfile.DIRTYPE
                tf.addfile(ti)
            elif e["type"] == "l":
                ti.type, ti.linkname = tarfile.SYMTYPE, e["target"]
                tf.addfile(ti)
            elif e["type"] == "h":
                ti.type, ti.linkname = tarfile.LNKTYPE, "data" + e["target"]
                tf.addfile(ti)
            else:
                ti.size = e["size"]
                with open(e["ap"], "rb") as f:
                    tf.addfile(ti, f)
    os.replace(tmp, out)
    return out


# ---- inspect / verify / extract --------------------------------------------

def _check_xz(path):
    try:
        with open(path, "rb") as f:
            if f.read(6) != XZ_MAGIC:
                raise AxError("%s: unknown compressor (want xz)" % path)
    except OSError as e:
        raise AxError(str(e))


def _member_text(tf, name):
    try:
        f = tf.extractfile(name)
    except KeyError:
        raise AxError("archive missing %s" % name)
    if f is None:
        raise AxError("%s is not a regular file" % name)
    return f.read().decode("utf-8")


def inspect(path):
    """Return (info dict, AXFILES lines). Raises AxError."""
    _check_xz(path)
    try:
        with tarfile.open(path, "r:xz") as tf:
            info = parse_axinfo(_member_text(tf, "AXINFO"))
            files = _member_text(tf, "AXFILES").splitlines()
    except (tarfile.TarError, OSError, UnicodeDecodeError, EOFError) as e:
        raise AxError("%s: %s" % (path, e))
    return info, files


def _parse_manifest(lines, problems):
    want = {}
    for n, l in enumerate(lines, 1):
        parts = l.split(" ", 5)
        if len(parts) != 6 or parts[0] not in "fdlh" or len(parts[0]) != 1:
            problems.append("AXFILES line %d: malformed" % n)
            continue
        t, mode, ids, size, sha, rest = parts
        target = None
        if t in ("l", "h"):
            rest, sep, target = rest.partition(" -> ")
            if not sep:
                problems.append("AXFILES line %d: missing ' -> target'" % n)
                continue
            target = unesc(target)
        path = unesc(rest)
        if (not re.match(r"^[0-7]{4}$", mode) or not size.isdigit()
                or not re.match(r"^\d+:\d+$", ids)):
            problems.append("AXFILES line %d: bad mode, uid:gid or size" % n)
            continue
        if path in want:
            problems.append("AXFILES line %d: duplicate path %s" % (n, path))
        want[path] = dict(type=t, ids=ids, mode=int(mode, 8), size=int(size), sha=sha, target=target)
    return want


def verify(path):
    """Check the archive against FORMAT.md section 7. Returns problem list."""
    info, lines = inspect(path)
    problems = check_info(info)
    want = _parse_manifest(lines, problems)
    paths = [l.split(" ", 5)[5].split(" -> ")[0].encode() for l in lines
             if len(l.split(" ", 5)) == 6]
    if paths != sorted(paths):
        problems.append("AXFILES not sorted bytewise by path")
    seen, total, order = set(), 0, []
    with tarfile.open(path, "r:xz") as tf:
        names = tf.getnames()
        rank = {"AXINFO": 0, "AXFILES": 1, "AXCONFIG": 2, "scripts": 3, "data": 4}
        for nm in names:
            top = nm.split("/")[0]
            if top not in rank:
                problems.append("unknown top-level member %s" % nm)
            else:
                order.append(rank[top])
        if order != sorted(order):
            problems.append("members out of order")
        for m in tf:
            if "/" not in m.name:
                continue
            top, rel = m.name.split("/", 1)
            if top not in ("data", "scripts"):
                continue
            try:
                safe_path(rel)
            except AxError:
                problems.append("unsafe member %s" % m.name)
                continue
            ip = ("@scripts/" + rel) if top == "scripts" else "/" + rel
            seen.add(ip)
            ent = want.get(ip)
            if ent is None:
                problems.append("not in AXFILES: %s" % ip)
                continue
            if m.isreg():
                h = hashlib.sha256(tf.extractfile(m).read()).hexdigest()
                kind = "f"
                if h != ent["sha"]:
                    problems.append("hash mismatch: %s" % ip)
                if m.size != ent["size"]:
                    problems.append("size mismatch: %s" % ip)
                if ip[0] == "/":
                    total += m.size
            elif m.isdir():
                kind = "d"
            elif m.issym():
                kind = "l"
                if m.linkname != ent["target"]:
                    problems.append("symlink target mismatch: %s" % ip)
                elif _sha_s(m.linkname) != ent["sha"]:
                    problems.append("hash mismatch: %s" % ip)
            elif m.islnk():
                kind = "h"
                if "/" + m.linkname[5:] != ent["target"]:
                    problems.append("hardlink target mismatch: %s" % ip)
            else:
                problems.append("disallowed member type: %s" % m.name)
                continue
            if kind != ent["type"]:
                problems.append("type mismatch: %s" % ip)
            if "%d:%d" % (m.uid, m.gid) != ent["ids"]:
                problems.append("uid:gid mismatch: %s" % ip)
            if stat.S_IMODE(m.mode) != ent["mode"] and kind != "l":
                problems.append("mode mismatch: %s" % ip)
    for p in want:
        if p not in seen:
            problems.append("listed but missing: %s" % p)
    try:
        if info.get("InstalledSize") != str(total):
            problems.append("InstalledSize %s != payload size %d"
                            % (info.get("InstalledSize"), total))
        with tarfile.open(path, "r:xz") as tf:
            if "AXCONFIG" in tf.getnames():
                problems += check_axconfig(_member_text(tf, "AXCONFIG"),
                                           {p: e["type"] for p, e in want.items()})
    except (AxError, tarfile.TarError) as e:
        problems.append(str(e))
    return problems


def extract(path, dest):
    probs = verify(path)
    if probs:
        raise AxError("refusing to extract: " + "; ".join(probs))
    os.makedirs(dest, exist_ok=True)
    with tarfile.open(path, "r:xz") as tf:
        for m in tf:
            if not m.name.startswith("data/"):
                continue
            m.name = m.name[5:]
            if m.islnk():
                m.linkname = m.linkname[5:]
            tf.extract(m, dest, filter="fully_trusted" if m.islnk() else "data")


def main(argv=None):
    ap = argparse.ArgumentParser(prog="axpkg", description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build")
    b.add_argument("srcdir")
    b.add_argument("-o", "--outdir", default=".")
    for c in ("info", "list", "verify"):
        sub.add_parser(c).add_argument("pkg")
    e = sub.add_parser("extract")
    e.add_argument("pkg")
    e.add_argument("dest")
    a = ap.parse_args(argv)
    try:
        if a.cmd == "build":
            print(build(a.srcdir, a.outdir))
        elif a.cmd == "info":
            sys.stdout.write(render_axinfo(inspect(a.pkg)[0]))
        elif a.cmd == "list":
            print("\n".join(inspect(a.pkg)[1]))
        elif a.cmd == "verify":
            p = verify(a.pkg)
            for x in p:
                print("FAIL", x)
            print("ok" if not p else "%d problem(s)" % len(p))
            return 1 if p else 0
        elif a.cmd == "extract":
            extract(a.pkg, a.dest)
    except AxError as ex:
        print("axpkg: %s" % ex, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
