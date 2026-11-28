#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axstage: stage an .axpkg and place its files into an ax rootfs DIRECTORY.

T039, docs/ax/FORMAT.md (path rules, AXFILES), TRANSACTIONS.md phases 6 and 7.
Python 3 stdlib only. Never touches the host root: every API takes a `root`
directory that must contain the marker file `.ax-root` (made by `ax init`) and
must not be `/`; the marker is a regular file (not a symlink) whose first line is
`axiovarn-ax-root 1` (same rule as axsandbox). `root` is a path string or an axsandbox.Root (anything with a
`.path` attribute).

API (all errors raise StageError with .code):
  extract(archive, stagedir, root=None, max_bytes=None) -> Manifest
  load_manifest(stagedir) -> Manifest
  place(root, stagedir, entry, undo_dir, suffix="") -> "placed"|"exists"
  unplace(root, rel, undo_dir, expect_sha256=None, kind=None) -> "removed"|"removed-modified"|"missing"|"kept"
  lstat_in_root(root, rel) -> stat_result|None   (verify; E_PATH if a parent is a symlink)
  undo_place(root, rel, undo_dir, suffix="") -> "restored"|"removed"|"kept"|"noop"
  undo_unplace(root, rel, undo_dir) -> "restored"|"noop"
  copy_aside(root, rel, suffix, undo_dir) -> "copied"|"missing"   (config: F -> F.axsave)
  sweep(root) -> [removed paths]   leftover .axtmp-* after a kill; call under the lock

Codes: E_PATH   unsafe path, link, member type or mode in the archive; a SYMLINK
                anywhere in a payload path in the rootfs (parent component, or a
                package directory entry that is a symlink): always E_PATH in
                place, unplace and lstat_in_root (L12 ruling)
       E_VERIFY hash, size, type or manifest mismatch
       E_PLACE  non-symlink clash: a directory is in the way of a file, a package
                directory entry is a regular file, a parent component is a
                regular file
       E_STAGE  staging area or archive problem (I/O, not empty, outside staging)
(E_CONFLICT, ownership of paths, is the caller's: axtxn checks axdb first.)

Safety rules:
- Paths follow FORMAT.md 1.3 (axpkg.safe_path): no absolute, `..`, `.`, empty
  components, NUL, backslash, reserved suffixes .axnew .axsave .axorig.
- Only regular files, directories, symlinks and hardlinks to an earlier regular
  member of the same package. Device nodes, FIFOs, sockets: rejected.
- A relative symlink whose target leaves the package payload root is rejected.
  Absolute symlink targets are refused too (axsandbox.check_link rule, W01).
  Symlinks are never followed by this module.
- Destination walks open each directory with O_NOFOLLOW relative to a dir fd, so
  a symlink anywhere in the path (planted by the package or already present)
  is refused instead of followed (no merged-/usr symlink dirs yet; see TODO below).
- Files are written to a temp name in the destination directory, fsync'ed,
  chmod'ed and renamed over the target: each file appears atomically.
- The previous file is kept (hardlink, else copy) under undo_dir/old/<rel>;
  paths the transaction creates get an empty marker undo_dir/new/<rel> (rel is
  escaped flat: "/" becomes "%2F", "%" becomes "%25"). Undo
  functions use those and are idempotent, so a crash can be rolled back again.
TODO: merged-/usr layouts where /bin is a symlink to usr/bin need a reviewed
`follow_dirlinks` mode. Not implemented; those paths are refused (E_PATH).
"""
import errno
import hashlib
import json
import os
import posixpath
import shutil
import stat
import sys
import tarfile
import uuid

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import axmeta  # noqa: E402
import axpkg  # noqa: E402

MARKER = ".ax-root"
MAGIC = "axiovarn-ax-root 1"  # same as axsandbox.MAGIC
TMPLOG_REL = "var/lib/ax/tmpdirs.log"
TMP_PREFIX = ".axtmp-"
_NOTED = set()
STAGING_REL = os.path.join("var", "lib", "ax", "staging")
SUFFIXES = ("", ".axnew")
CHUNK = 1 << 20
_O_DIR = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC


class StageError(Exception):
    def __init__(self, code, msg):
        Exception.__init__(self, "%s: %s" % (code, msg))
        self.code = code
        self.msg = msg


class Entry(object):
    """One payload entry. rel has no leading slash. kind: f d l h.
    target: link target for l and h (for h, a rel path without leading slash)."""

    def __init__(self, rel, kind, mode, sha256, size=0, uid=0, gid=0, target=None, config=False, flags=None):
        self.rel, self.kind, self.mode, self.sha256 = rel, kind, mode, sha256
        self.size, self.uid, self.gid, self.target = size, uid, gid, target
        self.config, self.flags = config, flags or {}

    def to_dict(self):
        return dict(self.__dict__)

    def __repr__(self):
        return "Entry(%s %s %04o)" % (self.kind, self.rel, self.mode)


class Manifest(object):
    """info: AXINFO dict. files: Entry list in AXFILES (path) order.
    scripts: hook names present (files are in <stagedir>/scripts/). stagedir: where
    the payload is staged (<stagedir>/data/<rel>)."""

    def __init__(self, info, files, scripts, stagedir):
        self.info, self.files, self.scripts, self.stagedir = info, files, scripts, stagedir

    def order(self):
        """Placement order: directories (shallow first), then files and symlinks,
        then hardlinks (their targets exist by then)."""
        dirs = sorted((e for e in self.files if e.kind == "d"), key=lambda e: e.rel.count("/"))
        mid = [e for e in self.files if e.kind in ("f", "l")]
        hard = [e for e in self.files if e.kind == "h"]
        return dirs + mid + hard

    def config_entries(self):
        return [e for e in self.files if e.config]

    def to_json(self):
        return json.dumps({"info": self.info, "scripts": self.scripts,
                           "files": [e.to_dict() for e in self.files]}, indent=1, sort_keys=True)


# ---------- helpers ----------

def _err(code, msg):
    return StageError(code, msg)


def _check_rel(rel):
    try:
        return axpkg.safe_path(rel)
    except axpkg.AxError as e:
        raise _err("E_PATH", str(e))


def _root_path(root):
    """Same checks as axsandbox: real path is not /, marker is a regular file
    (not a symlink) whose first line is the magic line."""
    path = getattr(root, "path", root)
    path = os.fspath(path)
    if not isinstance(path, str) or not path or "\0" in path:
        raise _err("E_PATH", "root must be a non-empty str path")
    real = os.path.realpath(path)
    if real == os.sep:
        raise _err("E_PATH", "refusing the host root")
    m = os.path.join(real, MARKER)
    try:
        st = os.lstat(m)
    except OSError:
        raise _err("E_PATH", "%s is not an ax root (no %s)" % (path, MARKER))
    if not stat.S_ISREG(st.st_mode):
        raise _err("E_PATH", "%s is not a regular file in %s" % (MARKER, path))
    try:
        with open(m, "r", encoding="utf-8") as f:
            first = f.readline().rstrip("\n")
    except (OSError, UnicodeDecodeError) as ex:
        raise _err("E_PATH", "cannot read %s: %s" % (MARKER, ex))
    if first != MAGIC:
        raise _err("E_PATH", "%s has the wrong magic line in %s" % (MARKER, path))
    return real


class _RootFd(object):
    def __init__(self, root):
        self.path = _root_path(root)

    def __enter__(self):
        try:
            self.fd = os.open(self.path, _O_DIR)
        except OSError as e:
            raise _err("E_PATH", "cannot open root: %s" % e.strerror)
        return self.fd

    def __exit__(self, *a):
        os.close(self.fd)


def _u(undo_dir, kind, rel):
    """Flat undo entry path: undo_dir/<kind>/<rel with % and / escaped>. Flat so
    a stashed directory never collides with stashed files below it."""
    os.makedirs(os.path.join(undo_dir, kind), mode=0o700, exist_ok=True)
    return os.path.join(undo_dir, kind, rel.replace("%", "%25").replace("/", "%2F"))


def _touch_marker(undo_dir, rel):
    new = _u(undo_dir, "new", rel)
    old = _u(undo_dir, "old", rel)
    if os.path.lexists(new) or os.path.lexists(old):
        return
    open(new, "wb").close()


def _open_parent(root_fd, rel, create, undo_dir):
    """Return (parent_fd, name) for rel, walking with O_NOFOLLOW. Missing parent
    directories are created (and marked new for undo) when create is true."""
    comps = rel.split("/")
    fd = os.dup(root_fd)
    try:
        walked = []
        for c in comps[:-1]:
            walked.append(c)
            try:
                nfd = os.open(c, _O_DIR, dir_fd=fd)
            except FileNotFoundError:
                if not create:
                    raise _err("E_PLACE", "missing directory /%s" % "/".join(walked))
                os.mkdir(c, 0o755, dir_fd=fd)
                _touch_marker(undo_dir, "/".join(walked))
                nfd = os.open(c, _O_DIR, dir_fd=fd)
            except OSError as e:
                raise _obstacle(fd, c, "/" + "/".join(walked), e)
            os.close(fd)
            fd = nfd
        return fd, comps[-1]
    except BaseException:
        os.close(fd)
        raise


def _obstacle(fd, name, shown, ex):
    """Classify why directory `name` under fd could not be opened (O_NOFOLLOW):
    a symlink is always E_PATH (sandbox refusal); anything else is E_PLACE."""
    st = _lstat(name, fd)
    if st is not None and stat.S_ISLNK(st.st_mode):
        return _err("E_PATH", "%s is a symlink; payload paths never go through symlinks" % shown)
    return _err("E_PLACE", "%s is not a directory (%s)" % (shown, ex.strerror))


def _lstat(name, dir_fd):
    try:
        return os.stat(name, dir_fd=dir_fd, follow_symlinks=False)
    except FileNotFoundError:
        return None


def _tmpname():
    return "%s%d-%s" % (TMP_PREFIX, os.getpid(), uuid.uuid4().hex[:10])


def _note_tmpdir(rfd, drel):
    """Record (fsync'ed) that temp files may appear in directory drel, BEFORE one
    is created, so sweep() can find leftovers after a SIGKILL."""
    key = (os.fstat(rfd).st_ino, os.fstat(rfd).st_dev, drel)
    if key in _NOTED:
        return
    afd = _walk_dirs(rfd, "var/lib/ax")
    try:
        fd = os.open("tmpdirs.log", os.O_WRONLY | os.O_CREAT | os.O_APPEND | os.O_NOFOLLOW | os.O_CLOEXEC,
                     0o600, dir_fd=afd)
        try:
            os.write(fd, (drel + "\n").encode())
            os.fsync(fd)
        finally:
            os.close(fd)
    finally:
        os.close(afd)
    _NOTED.add(key)


def _walk_dirs(rfd, rel):
    """Open directory rel under rfd, creating it (mode 0755), never following links."""
    fd = os.dup(rfd)
    try:
        for c in rel.split("/"):
            try:
                nfd = os.open(c, _O_DIR, dir_fd=fd)
            except FileNotFoundError:
                os.mkdir(c, 0o755, dir_fd=fd)
                nfd = os.open(c, _O_DIR, dir_fd=fd)
            except OSError as ex:
                raise _obstacle(fd, c, c, ex)
            os.close(fd)
            fd = nfd
        return fd
    except BaseException:
        os.close(fd)
        raise


def _dirrel(rel):
    return posixpath.dirname(rel) or "."


def _fsync_dir(fd):
    try:
        os.fsync(fd)
    except OSError:
        pass


def _chown(fd_or_path, uid, gid, dir_fd=None, name=None):
    if os.geteuid() != 0:
        return
    try:
        if name is not None:
            os.chown(name, uid, gid, dir_fd=dir_fd, follow_symlinks=False)
        else:
            os.fchown(fd_or_path, uid, gid)
    except OSError:
        pass


def _sha_str(s):
    return hashlib.sha256(s.encode()).hexdigest()


# ---------- extract ----------

def _parse_axfiles(lines):
    """Returns (payload {rel: Entry}, scripts {name: Entry}). Hook scripts are listed
    as '@scripts/<name>' (FORMAT.md 5); everything else is an absolute path."""
    out = {}
    hooks = {}
    for n, l in enumerate(lines, 1):
        parts = l.split(" ", 5)
        if len(parts) != 6 or parts[0] not in ("f", "d", "l", "h"):
            raise _err("E_VERIFY", "AXFILES line %d malformed" % n)
        t, mode, ids, size, sha, rest = parts
        target = None
        if t in ("l", "h"):
            rest, sep, target = rest.partition(" -> ")
            if not sep:
                raise _err("E_VERIFY", "AXFILES line %d: missing target" % n)
            target = axpkg.unesc(target)
        path = axpkg.unesc(rest)
        if path.startswith("@scripts/"):
            hooks[path[9:]] = Entry("@scripts/" + path[9:], t, int(mode, 8), sha, int(size))
            continue
        if not path.startswith("/"):
            raise _err("E_PATH", "AXFILES line %d: path not absolute" % n)
        try:
            uid, gid = (int(x) for x in ids.split(":"))
            m = int(mode, 8)
        except ValueError:
            raise _err("E_VERIFY", "AXFILES line %d: bad mode or ids" % n)
        rel = _check_rel(path[1:])
        if rel in out:
            raise _err("E_VERIFY", "AXFILES duplicate path /%s" % rel)
        if t == "h":
            target = _check_rel(target.lstrip("/"))
        out[rel] = Entry(rel, t, m, sha, int(size), uid, gid, target)
    return out, hooks


def _link_ok(rel, target):
    """Relative symlink targets must stay inside the payload root. Absolute
    targets are refused (same rule as axsandbox.check_link): they would be read
    literally by host tools."""
    if target.startswith("/") or "\0" in target or not target:
        return False
    base = posixpath.dirname(rel)
    joined = posixpath.normpath(posixpath.join(base, target))
    return not (joined == ".." or joined.startswith("../"))


def _write_member(tf, m, dest_fd, name, entry, limit):
    """Write regular member m to name under dest_fd, hashing while writing."""
    src = tf.extractfile(m)
    h = hashlib.sha256()
    fd = os.open(name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW | os.O_CLOEXEC, 0o600, dir_fd=dest_fd)
    n = 0
    try:
        with os.fdopen(fd, "wb", closefd=False) as out:
            while True:
                b = src.read(CHUNK)
                if not b:
                    break
                n += len(b)
                if n > entry.size or (limit is not None and n > limit):
                    raise _err("E_VERIFY", "/%s is larger than AXFILES says" % entry.rel)
                h.update(b)
                out.write(b)
        os.fchmod(fd, entry.mode)
        os.fsync(fd)
    finally:
        os.close(fd)
    if n != entry.size or h.hexdigest() != entry.sha256:
        raise _err("E_VERIFY", "hash or size mismatch: /%s" % entry.rel)


def extract(archive, stagedir, root=None, max_bytes=None):
    """Verify the archive's structure (axpkg.verify) and unpack it into stagedir
    (must not exist or be empty; with `root` it must be under
    <root>/var/lib/ax/staging). Layout: data/<rel>, scripts/<hook>, manifest.json.
    On any failure stagedir is removed. Returns a Manifest.
    Signature and trust checks are the caller's (axverify/axtrust) and must have
    passed for this exact file before calling."""
    stagedir = os.path.abspath(stagedir)
    if root is not None:
        base = os.path.realpath(os.path.join(_root_path(root), STAGING_REL))
        if not os.path.realpath(stagedir).startswith(base + os.sep):
            raise _err("E_STAGE", "stagedir is outside <root>/%s" % STAGING_REL)
    if os.path.lexists(stagedir) and (os.path.islink(stagedir) or not os.path.isdir(stagedir) or os.listdir(stagedir)):
        raise _err("E_STAGE", "stagedir exists and is not an empty directory")
    created = not os.path.exists(stagedir)
    try:
        os.makedirs(stagedir, mode=0o700, exist_ok=True)
        return _extract(archive, stagedir, max_bytes)
    except BaseException as ex:
        shutil.rmtree(stagedir, ignore_errors=True) if created else _empty_dir(stagedir)
        if isinstance(ex, StageError):
            raise
        if isinstance(ex, (axpkg.AxError, tarfile.TarError, OSError, EOFError, UnicodeDecodeError)):
            raise _err("E_STAGE", str(ex))
        raise


def _empty_dir(path):
    for n in os.listdir(path):
        p = os.path.join(path, n)
        if os.path.isdir(p) and not os.path.islink(p):
            shutil.rmtree(p, ignore_errors=True)
        else:
            os.unlink(p)


def _extract(archive, stagedir, max_bytes):
    probs = axpkg.verify(archive)
    if probs:
        raise _err("E_VERIFY", "; ".join(probs[:5]))
    info, lines = axpkg.inspect(archive)
    payload, hook_want = _parse_axfiles(lines)
    cfg = {}
    data_fd_path = os.path.join(stagedir, "data")
    os.mkdir(data_fd_path, 0o700)
    scripts = []
    seen = set()
    total = 0
    with tarfile.open(archive, "r:xz") as tf:
        if "AXCONFIG" in tf.getnames():
            try:
                for ce in axmeta.parse_axconfig(axpkg._member_text(tf, "AXCONFIG"), {"/" + r for r in payload}):
                    cfg[ce.path.lstrip("/")] = ce
            except axmeta.AxMetaError as e:
                raise _err("E_VERIFY", str(e))
        dfd = os.open(data_fd_path, _O_DIR)
        try:
            for m in tf:
                top, _, rel = m.name.partition("/")
                if top in ("AXINFO", "AXFILES", "AXCONFIG") and not rel:
                    continue
                if top == "scripts":
                    scripts.append(_stage_script(tf, m, rel, stagedir, hook_want))
                    continue
                if top != "data":
                    raise _err("E_PATH", "unknown member %s" % m.name)
                if not rel:
                    if not m.isdir():
                        raise _err("E_PATH", "data is not a directory")
                    continue
                rel = _check_rel(rel)
                if rel in seen:
                    raise _err("E_PATH", "duplicate member /%s" % rel)
                seen.add(rel)
                e = payload.get(rel)
                if e is None:
                    raise _err("E_VERIFY", "not in AXFILES: /%s" % rel)
                total += _stage_member(tf, m, e, dfd, seen, max_bytes, total)
        finally:
            os.close(dfd)
    missing = set(payload) - seen
    if missing:
        raise _err("E_VERIFY", "listed but missing: /%s" % sorted(missing)[0])
    for rel, ce in cfg.items():
        payload[rel].config = True
        payload[rel].flags = {"noreplace": ce.noreplace, "managed": ce.managed}
    files = [payload[k] for k in sorted(payload, key=lambda r: r.encode())]
    mf = Manifest(info, files, sorted(scripts), stagedir)
    tmp = os.path.join(stagedir, ".manifest.tmp")
    with open(tmp, "w") as f:
        f.write(mf.to_json())
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, os.path.join(stagedir, "manifest.json"))
    return mf


def _stage_script(tf, m, name, stagedir, hook_want):
    if "/" in name or name not in axpkg.HOOKS or not m.isreg() or name not in hook_want:
        raise _err("E_PATH", "bad hook member scripts/%s" % name)
    os.makedirs(os.path.join(stagedir, "scripts"), mode=0o700, exist_ok=True)
    dst = os.path.join(stagedir, "scripts", name)
    src = tf.extractfile(m)
    h = hashlib.sha256()
    with open(dst, "xb") as out:
        n = 0
        for b in iter(lambda: src.read(CHUNK), b""):
            n += len(b)
            if n > (16 << 20):
                raise _err("E_PATH", "hook scripts/%s is too large" % name)
            h.update(b)
            out.write(b)
    if h.hexdigest() != hook_want[name].sha256 or n != hook_want[name].size:
        raise _err("E_VERIFY", "hash or size mismatch: scripts/%s" % name)
    os.chmod(dst, 0o700)
    return name


def _stage_member(tf, m, e, dfd, seen, max_bytes, total):
    """Create one member under the staging data dir. Returns bytes written."""
    mode = stat.S_IMODE(m.mode)
    if mode != e.mode:
        raise _err("E_VERIFY", "mode mismatch: /%s" % e.rel)
    if e.kind != "l" and mode & ~0o7777:
        raise _err("E_PATH", "bad mode on /%s" % e.rel)
    if e.kind == "d" and (mode & 0o700) != 0o700:
        raise _err("E_PATH", "directory /%s lacks owner rwx" % e.rel)
    if (mode & 0o6000) and e.kind != "f":
        raise _err("E_PATH", "setuid or setgid on a non-file /%s" % e.rel)
    pfd, name = _stage_parent(dfd, e.rel)
    try:
        if m.isdir():
            if e.kind != "d":
                raise _err("E_VERIFY", "type mismatch: /%s" % e.rel)
            try:
                os.mkdir(name, 0o700, dir_fd=pfd)
            except FileExistsError:
                pass
            os.chmod(name, 0o700, dir_fd=pfd)  # real mode applied at place time
            return 0
        if m.isreg():
            if e.kind != "f":
                raise _err("E_VERIFY", "type mismatch: /%s" % e.rel)
            if max_bytes is not None and total + m.size > max_bytes:
                raise _err("E_STAGE", "payload exceeds max_bytes")
            _write_member(tf, m, pfd, name, e, None)
            return e.size
        if m.issym():
            if e.kind != "l" or m.linkname != e.target:
                raise _err("E_VERIFY", "symlink mismatch: /%s" % e.rel)
            if not _link_ok(e.rel, m.linkname):
                raise _err("E_PATH", "symlink /%s escapes the payload root (%s)" % (e.rel, m.linkname))
            if _sha_str(m.linkname) != e.sha256:
                raise _err("E_VERIFY", "symlink hash mismatch: /%s" % e.rel)
            os.symlink(m.linkname, name, dir_fd=pfd)
            return 0
        if m.islnk():
            if e.kind != "h":
                raise _err("E_VERIFY", "type mismatch: /%s" % e.rel)
            if not m.linkname.startswith("data/"):
                raise _err("E_PATH", "hardlink /%s target outside data/" % e.rel)
            trel = _check_rel(m.linkname[5:])
            if trel not in seen or trel == e.rel:
                raise _err("E_PATH", "hardlink /%s must point to an earlier member" % e.rel)
            tfd, tname = _stage_parent(dfd, trel)
            try:
                st = _lstat(tname, tfd)
                if st is None or not stat.S_ISREG(st.st_mode):
                    raise _err("E_PATH", "hardlink /%s target is not a regular file" % e.rel)
                os.link(tname, name, src_dir_fd=tfd, dst_dir_fd=pfd, follow_symlinks=False)
            finally:
                os.close(tfd)
            e.target = trel
            return 0
        raise _err("E_PATH", "disallowed member type: %s" % m.name)
    finally:
        os.close(pfd)


def _stage_parent(dfd, rel):
    """Like _open_parent for the staging tree (no undo markers; parents are made)."""
    comps = rel.split("/")
    fd = os.dup(dfd)
    try:
        for c in comps[:-1]:
            try:
                nfd = os.open(c, _O_DIR, dir_fd=fd)
            except FileNotFoundError:
                os.mkdir(c, 0o700, dir_fd=fd)
                nfd = os.open(c, _O_DIR, dir_fd=fd)
            except OSError as ex:
                raise _err("E_PATH", "member writes through a symlink or file at %s (%s)" % (c, ex.strerror))
            os.close(fd)
            fd = nfd
        return fd, comps[-1]
    except BaseException:
        os.close(fd)
        raise


def load_manifest(stagedir):
    """Read <stagedir>/manifest.json written by extract (crash recovery)."""
    try:
        with open(os.path.join(stagedir, "manifest.json")) as f:
            d = json.load(f)
        files = []
        for x in d["files"]:
            e = Entry(x["rel"], x["kind"], x["mode"], x["sha256"], x["size"], x["uid"], x["gid"],
                      x["target"], x["config"], x["flags"])
            files.append(e)
        return Manifest(d["info"], files, d["scripts"], os.path.abspath(stagedir))
    except (OSError, ValueError, KeyError) as ex:
        raise _err("E_STAGE", "cannot read staged manifest: %s" % ex)


# ---------- place and undo ----------

def _stash(undo_dir, rel, pfd, name, st):
    """Keep the file about to be replaced or removed under undo_dir/old/<rel>."""
    old = _u(undo_dir, "old", rel)
    if os.path.lexists(old):
        return
    if stat.S_ISDIR(st.st_mode):
        os.mkdir(old, stat.S_IMODE(st.st_mode) | 0o700)
        os.chmod(old, stat.S_IMODE(st.st_mode))
        return
    try:
        os.link(name, old, src_dir_fd=pfd, follow_symlinks=False)
        return
    except OSError as ex:
        if ex.errno not in (errno.EXDEV, errno.EPERM, errno.EMLINK, errno.EOPNOTSUPP):
            raise _err("E_STAGE", "cannot keep old /%s: %s" % (rel, ex.strerror))
    if stat.S_ISLNK(st.st_mode):
        os.symlink(os.readlink(name, dir_fd=pfd), old)
        return
    src = os.open(name, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC, dir_fd=pfd)
    try:
        with os.fdopen(src, "rb", closefd=False) as s, open(old, "xb") as d:
            shutil.copyfileobj(s, d, CHUNK)
        os.chmod(old, stat.S_IMODE(st.st_mode))
    finally:
        os.close(src)


def _install_temp(pfd, name, writer, rfd, drel):
    """Run writer(tmpname) then rename tmpname over name atomically. The directory
    is logged first so sweep() can remove a temp file left by a killed process."""
    _note_tmpdir(rfd, drel)
    tmp = _tmpname()
    try:
        writer(tmp)
        os.rename(tmp, name, src_dir_fd=pfd, dst_dir_fd=pfd)
    except BaseException:
        try:
            os.unlink(tmp, dir_fd=pfd)
        except OSError:
            pass
        raise
    _fsync_dir(pfd)


def _copy_to_temp(src_path, pfd, tmp, mode, uid, gid, expect_sha=None, expect_size=None):
    sfd = os.open(src_path, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC)
    try:
        h = hashlib.sha256()
        n = 0
        dfd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW | os.O_CLOEXEC, 0o600, dir_fd=pfd)
        try:
            while True:
                b = os.read(sfd, CHUNK)
                if not b:
                    break
                h.update(b)
                n += len(b)
                view = memoryview(b)
                while view:
                    view = view[os.write(dfd, view):]
            if expect_sha is not None and (h.hexdigest() != expect_sha or n != expect_size):
                raise _err("E_VERIFY", "staged file changed on disk: %s" % os.path.basename(src_path))
            os.fchmod(dfd, mode)
            _chown(dfd, uid, gid)
            os.fsync(dfd)
        finally:
            os.close(dfd)
    finally:
        os.close(sfd)


def place(root, stagedir, entry, undo_dir, suffix=""):
    """Place one staged entry into root, atomically. suffix ".axnew" writes the
    shipped version of a config file next to the live one (CONFIG-SNAPSHOTS)."""
    rel = _check_rel(entry.rel)
    if suffix not in SUFFIXES:
        raise _err("E_PATH", "bad suffix %r" % suffix)
    trel = rel + suffix
    if entry.kind not in ("f", "d", "l", "h"):
        raise _err("E_PATH", "bad entry kind %r" % entry.kind)
    src = os.path.join(os.path.abspath(stagedir), "data", rel)
    with _RootFd(root) as rfd:
        pfd, name = _open_parent(rfd, trel, True, undo_dir)
        try:
            st = _lstat(name, pfd)
            if entry.kind == "d":
                if st is None:
                    os.mkdir(name, 0o700, dir_fd=pfd)
                    _touch_marker(undo_dir, trel)
                    os.chmod(name, entry.mode, dir_fd=pfd)
                    _chown(None, entry.uid, entry.gid, pfd, name)
                    return "placed"
                if stat.S_ISLNK(st.st_mode):
                    raise _err("E_PATH", "/%s is a symlink; payload paths never go through symlinks" % trel)
                if not stat.S_ISDIR(st.st_mode):
                    raise _err("E_PLACE", "/%s exists and is not a directory" % trel)
                return "exists"
            if st is not None and stat.S_ISDIR(st.st_mode):
                raise _err("E_PLACE", "/%s is a directory" % trel)
            if st is not None:
                _stash(undo_dir, trel, pfd, name, st)
            else:
                _touch_marker(undo_dir, trel)
            if entry.kind == "f":
                _install_temp(pfd, name, lambda t: _copy_to_temp(src, pfd, t, entry.mode, entry.uid, entry.gid,
                                                                  entry.sha256, entry.size), rfd, _dirrel(trel))
            elif entry.kind == "l":
                target = os.readlink(src)
                if _sha_str(target) != entry.sha256:
                    raise _err("E_VERIFY", "staged symlink changed: /%s" % rel)
                _install_temp(pfd, name, lambda t: os.symlink(target, t, dir_fd=pfd), rfd, _dirrel(trel))
            else:  # hardlink to an already placed regular file
                trel_target = _check_rel(entry.target)
                tpfd, tname = _open_parent(rfd, trel_target, False, undo_dir)
                try:
                    tst = _lstat(tname, tpfd)
                    if tst is None or not stat.S_ISREG(tst.st_mode):
                        raise _err("E_PLACE", "hardlink target /%s is not placed" % trel_target)
                    _install_temp(pfd, name, lambda t: os.link(tname, t, src_dir_fd=tpfd, dst_dir_fd=pfd,
                                                               follow_symlinks=False), rfd, _dirrel(trel))
                finally:
                    os.close(tpfd)
            return "placed"
        finally:
            os.close(pfd)


def lstat_in_root(root, rel):
    """For verify code: os.stat_result of rel (lstat, last component not followed),
    or None if it does not exist. A symlink anywhere in the parent path raises
    E_PATH (sandbox refusal); a parent that is not a directory raises E_PLACE."""
    rel = _check_rel(rel)
    with _RootFd(root) as rfd:
        try:
            pfd, name = _open_parent(rfd, rel, False, os.devnull)
        except StageError as e:
            if e.code == "E_PLACE" and e.msg.startswith("missing directory"):
                return None
            raise
        try:
            return _lstat(name, pfd)
        finally:
            os.close(pfd)


def copy_aside(root, rel, suffix, undo_dir):
    """Copy the live file rel to rel+suffix (e.g. ".axsave") atomically, keeping
    mode. Used by the config policy before a shipped file replaces the user's."""
    rel = _check_rel(rel)
    if suffix not in (".axsave", ".axnew", ".axorig"):
        raise _err("E_PATH", "bad suffix %r" % suffix)
    with _RootFd(root) as rfd:
        pfd, name = _open_parent(rfd, rel, False, undo_dir)
        try:
            st = _lstat(name, pfd)
            if st is None:
                return "missing"
            if not stat.S_ISREG(st.st_mode):
                raise _err("E_PLACE", "/%s is not a regular file" % rel)
            dname = name + suffix
            dst = _lstat(dname, pfd)
            if dst is not None:
                if stat.S_ISDIR(dst.st_mode):
                    raise _err("E_PLACE", "/%s%s is a directory" % (rel, suffix))
                _stash(undo_dir, rel + suffix, pfd, dname, dst)
            else:
                _touch_marker(undo_dir, rel + suffix)
            live = "/proc/self/fd/%d/%s" % (pfd, name)  # same dir fd, no path walk of root
            _install_temp(pfd, dname, lambda t: _copy_to_temp(live, pfd, t, stat.S_IMODE(st.st_mode),
                                                              st.st_uid, st.st_gid), rfd, _dirrel(rel))
            return "copied"
        finally:
            os.close(pfd)


def unplace(root, rel, undo_dir, expect_sha256=None, kind=None):
    """Remove a path the package owned. The file is kept in undo_dir first.
    A non-empty directory is left alone ("kept"). A file whose hash differs from
    expect_sha256 is removed too but reported as "removed-modified".
    Pass kind="d" for a directory entry: if that path is now a symlink it is
    never removed (E_PATH, same rule as place)."""
    rel = _check_rel(rel)
    with _RootFd(root) as rfd:
        try:
            pfd, name = _open_parent(rfd, rel, False, undo_dir)
        except StageError as e:
            if e.code == "E_PLACE":
                return "missing"
            raise
        try:
            st = _lstat(name, pfd)
            if st is None:
                return "missing"
            if kind == "d" and stat.S_ISLNK(st.st_mode):
                raise _err("E_PATH", "/%s is a symlink where the package has a directory" % rel)
            if stat.S_ISDIR(st.st_mode):
                try:
                    os.rmdir(name, dir_fd=pfd)
                except OSError as ex:
                    if ex.errno in (errno.ENOTEMPTY, errno.EEXIST):
                        return "kept"
                    raise _err("E_PLACE", "cannot remove /%s: %s" % (rel, ex.strerror))
                _stash_removed_dir(undo_dir, rel, st)
                return "removed"
            modified = False
            if expect_sha256 is not None and stat.S_ISREG(st.st_mode):
                modified = _sha_at(pfd, name) != expect_sha256
            elif expect_sha256 is not None and stat.S_ISLNK(st.st_mode):
                modified = _sha_str(os.readlink(name, dir_fd=pfd)) != expect_sha256
            _stash(undo_dir, rel, pfd, name, st)
            os.unlink(name, dir_fd=pfd)
            _fsync_dir(pfd)
            return "removed-modified" if modified else "removed"
        finally:
            os.close(pfd)


def _stash_removed_dir(undo_dir, rel, st):
    old = _u(undo_dir, "old", rel)
    if not os.path.lexists(old):
        os.mkdir(old, 0o700)
        os.chmod(old, stat.S_IMODE(st.st_mode))


def _sha_at(pfd, name):
    fd = os.open(name, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC, dir_fd=pfd)
    try:
        h = hashlib.sha256()
        while True:
            b = os.read(fd, CHUNK)
            if not b:
                return h.hexdigest()
            h.update(b)
    finally:
        os.close(fd)


def _restore_old(rfd, rel, undo_dir):
    old = _u(undo_dir, "old", rel)
    if not os.path.lexists(old):
        return False
    pfd, name = _open_parent(rfd, rel, True, undo_dir + "/.undo-parents")
    try:
        if os.path.isdir(old) and not os.path.islink(old):
            st = _lstat(name, pfd)
            if st is None:
                os.mkdir(name, stat.S_IMODE(os.lstat(old).st_mode), dir_fd=pfd)
                os.chmod(name, stat.S_IMODE(os.lstat(old).st_mode), dir_fd=pfd)
            os.rmdir(old)
            return True
        try:
            os.rename(old, name, dst_dir_fd=pfd)
        except OSError as ex:
            if ex.errno != errno.EXDEV:
                raise _err("E_PLACE", "cannot restore /%s: %s" % (rel, ex.strerror))
            if os.path.islink(old):
                _install_temp(pfd, name, lambda t: os.symlink(os.readlink(old), t, dir_fd=pfd), rfd, _dirrel(rel))
            else:
                ost = os.lstat(old)
                _install_temp(pfd, name, lambda t: _copy_to_temp(old, pfd, t, stat.S_IMODE(ost.st_mode),
                                                                   ost.st_uid, ost.st_gid), rfd, _dirrel(rel))
            os.unlink(old)
        _fsync_dir(pfd)
        return True
    finally:
        os.close(pfd)


def undo_place(root, rel, undo_dir, suffix=""):
    """Reverse place(): put the old file back, or delete what the transaction
    created. Idempotent; safe to call again after a crash."""
    rel = _check_rel(rel) + suffix
    with _RootFd(root) as rfd:
        if _restore_old(rfd, rel, undo_dir):
            _drop_marker(undo_dir, rel)
            return "restored"
        new = _u(undo_dir, "new", rel)
        if not os.path.lexists(new):
            return "noop"
        try:
            pfd, name = _open_parent(rfd, rel, False, undo_dir)
        except StageError:
            os.unlink(new)
            return "removed"
        try:
            st = _lstat(name, pfd)
            result = "removed"
            if st is not None:
                if stat.S_ISDIR(st.st_mode):
                    try:
                        os.rmdir(name, dir_fd=pfd)
                    except OSError as ex:
                        if ex.errno in (errno.ENOTEMPTY, errno.EEXIST):
                            result = "kept"
                        else:
                            raise
                else:
                    os.unlink(name, dir_fd=pfd)
            if result == "removed":
                os.unlink(new)
            return result
        finally:
            os.close(pfd)


def _drop_marker(undo_dir, rel):
    new = _u(undo_dir, "new", rel)
    if os.path.lexists(new):
        os.unlink(new)


def undo_unplace(root, rel, undo_dir):
    """Reverse unplace(): restore the removed file or directory."""
    rel = _check_rel(rel)
    with _RootFd(root) as rfd:
        return "restored" if _restore_old(rfd, rel, undo_dir) else "noop"


def sweep(root):
    """Remove `.axtmp-*` files left in destination directories by a process that
    was killed during place/undo. Call from axtxn.recover() and at the start of
    every mutating transaction, while holding the ax lock (so no live temp file
    can be removed). Returns the list of removed paths (relative, no leading
    slash). Only regular files and symlinks named .axtmp-* in directories this
    module logged are touched."""
    removed = []
    with _RootFd(root) as rfd:
        try:
            afd = _walk_nocreate(rfd, "var/lib/ax")
        except StageError:
            return removed
        try:
            try:
                lfd = os.open("tmpdirs.log", os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC, dir_fd=afd)
            except FileNotFoundError:
                return removed
            with os.fdopen(lfd, "rb") as f:
                dirs = sorted(set(l.decode("utf-8", "replace") for l in f.read().split(b"\n") if l))
            for drel in dirs:
                try:
                    dfd = _walk_nocreate(rfd, "" if drel == "." else _check_rel(drel))
                except StageError:
                    continue  # directory is gone or no longer a plain directory
                try:
                    for n in os.listdir(dfd):
                        if not n.startswith(TMP_PREFIX):
                            continue
                        st = _lstat(n, dfd)
                        if st is not None and not stat.S_ISDIR(st.st_mode):
                            os.unlink(n, dir_fd=dfd)
                            removed.append(("" if drel == "." else drel + "/") + n)
                finally:
                    os.close(dfd)
            os.unlink("tmpdirs.log", dir_fd=afd)
            _NOTED.clear()
        finally:
            os.close(afd)
    return removed


def _walk_nocreate(rfd, rel):
    fd = os.dup(rfd)
    try:
        for c in (rel.split("/") if rel else []):
            try:
                nfd = os.open(c, _O_DIR, dir_fd=fd)
            except OSError as ex:
                raise _err("E_PATH", "%s: %s" % (c, ex.strerror))
            os.close(fd)
            fd = nfd
        return fd
    except BaseException:
        os.close(fd)
        raise


def main(argv=None):
    """Small debug CLI: axstage.py extract ARCHIVE STAGEDIR | list STAGEDIR."""
    argv = list(sys.argv[1:] if argv is None else argv)
    try:
        if len(argv) == 3 and argv[0] == "extract":
            m = extract(argv[1], argv[2])
        elif len(argv) == 2 and argv[0] == "list":
            m = load_manifest(argv[1])
        else:
            print("usage: axstage.py extract ARCHIVE STAGEDIR | list STAGEDIR", file=sys.stderr)
            return 2
    except StageError as e:
        print(e, file=sys.stderr)
        return 1
    for e in m.files:
        print("%s %04o /%s%s" % (e.kind, e.mode, e.rel, " (config)" if e.config else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
