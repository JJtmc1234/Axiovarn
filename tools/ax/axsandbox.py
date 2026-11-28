#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axsandbox: rootfs guard for the `ax` package manager (T039, phase 1).

`ax` only ever writes inside a rootfs DIRECTORY that `ax init` created and marked.
This module is the single place that decides whether a path may be touched.
Python 3 standard library only.

Rules (all enforced, none configurable):
  * The root must be an existing directory containing the marker file `.ax-root`
    (a regular file, not a symlink, starting with the magic line below).
    Without the marker the root is refused. `ax init` (init_root) creates it.
  * The host root `/` is refused, however it is spelled (`/`, `//`, `/.`, a
    symlink to `/`).
  * A path with a leading `/` is a HOST-absolute path, not root-relative. It is
    accepted only when it lies inside the root (L12 ruling). Callers that keep
    root-relative paths with a leading slash (for example "/var/lib/ax/db") must
    call rooted() first, which strips the slashes.
  * resolve(relpath) refuses: NUL bytes, backslashes, any `..` component (even
    one that would stay inside), an absolute path that is not inside the root,
    and any path whose resolution, following symlinks hop by hop, leaves the root.
  * Symlinks are followed only to check them. Absolute symlink targets are taken
    literally (not chroot style), so a link to `/etc/passwd` is an escape and is
    refused. A symlink loop is refused.

Python API
----------
  init_root(root)            create the marker (and the directory if missing);
                             refuses `/`, and refuses a non-empty directory that
                             has no marker. Idempotent when the marker exists.
  Sandbox(root)              raises SandboxError for a bad root. Alias: Root.
      .path, .abs(rel)       aliases of .root and .resolve(rel)
      .root                  real absolute path of the root (str)
      .resolve(relpath, check_target=True)
                             -> absolute path inside the root, or SandboxError.
                             The last component is NOT followed when it is a
                             symlink, but by default its target is checked and
                             must stay inside the root. remove, rmtree, rename and
                             lstat pass check_target=False: they act on the link
                             itself, so an escaping link can still be removed.
                             remove/rmtree/rename refuse the root and `.ax-root`.
      .check_link(relpath, target)
                             SandboxError unless a symlink at relpath pointing at
                             target would stay inside the root (call before
                             creating one).
      .open(root)            classmethod alias of Sandbox(root)
  rooted(path)               "/var/lib/ax" -> "var/lib/ax": explicit opt-in for callers
                             that use root-relative paths with a leading slash. A
                             path given to Sandbox methods WITH a leading slash is an
                             absolute host path and must lie inside the root.
  File operations (every path goes through resolve(); SandboxError on any refusal):
      .makedirs(path, mode=0o755)           .lstat(path)
      .open_write_atomic(path, mode=0o644)  context manager: temp file in the same
                                            directory, on clean exit flush, fsync,
                                            rename over target, fsync directory;
                                            on exception the temp file is removed
      .read_bytes(path)  .read_text(path)   .exists(path) .isdir(path)
      .listdir(path) -> sorted names        .remove(path)  .rmtree(path)
      .rename(src, dst)  (fsyncs the directories)           .fsync_dir(path)
  SandboxError(Exception)

The root is bound to the directory identity (device and inode) seen when the
Sandbox was created. If the real directory is replaced or removed afterwards,
every call raises SandboxError("root changed"). The original path string is not
looked up again, so swapping it for a symlink after open has no effect.

Limits: this is a path check, not an OS sandbox. A concurrent process that swaps a
directory for a symlink between resolve() and the later open() is not stopped
(TOCTOU). ax holds its transaction lock and uses the staging area on the same
filesystem; callers should open with O_NOFOLLOW where they can.
"""
import contextlib
import os
import shutil
import stat as _stat
import sys

MARKER = ".ax-root"
MAGIC = "axiovarn-ax-root 1"
MAX_LINK_HOPS = 40
MAX_PATH = 4096


class SandboxError(Exception):
    """A path or root was refused."""


def _real_root_ok(path):
    """Return the real absolute path of `path`, refusing the host root."""
    if not isinstance(path, (str, os.PathLike)):
        raise SandboxError("root must be a path")
    path = os.fspath(path)
    if isinstance(path, bytes):
        raise SandboxError("root must be a str path")
    if not path or "\0" in path:
        raise SandboxError("root is empty or contains NUL")
    real = os.path.realpath(path)
    if real == os.sep or os.path.splitdrive(real)[1] == os.sep:
        raise SandboxError("refusing the host root /")
    return real


def _marker_ok(real):
    m = os.path.join(real, MARKER)
    try:
        st = os.lstat(m)
    except OSError:
        raise SandboxError("root has no %s marker (run `ax init`): %s" % (MARKER, real))
    import stat
    if not stat.S_ISREG(st.st_mode):
        raise SandboxError("%s is not a regular file: %s" % (MARKER, real))
    try:
        with open(m, "r", encoding="utf-8") as f:
            first = f.readline().rstrip("\n")
    except (OSError, UnicodeDecodeError) as e:
        raise SandboxError("cannot read %s: %s" % (MARKER, e))
    if first != MAGIC:
        raise SandboxError("%s has the wrong magic line: %s" % (MARKER, real))


def init_root(root):
    """Create the rootfs marker. For `ax init`. Returns the real root path."""
    if not isinstance(root, (str, os.PathLike)) or not os.fspath(root):
        raise SandboxError("root must be a non-empty path")
    real = _real_root_ok(root)
    if os.path.lexists(real) and not os.path.isdir(real):
        raise SandboxError("root exists and is not a directory: %s" % real)
    if not os.path.isdir(real):
        os.makedirs(real, mode=0o755)
    marker = os.path.join(real, MARKER)
    if os.path.lexists(marker):
        _marker_ok(real)  # existing marker must be valid, else refuse
        return real
    if os.listdir(real):
        raise SandboxError("refusing to mark a non-empty directory without %s: %s"
                           % (MARKER, real))
    fd = os.open(marker, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o644)
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        f.write(MAGIC + "\n")
        f.write("created by ax init; marks a rootfs directory that ax may write to\n")
    return real


def _inside(path, root):
    return path == root or path.startswith(root + os.sep)


class Sandbox:
    def __init__(self, root):
        self.root = _real_root_ok(root)
        if not os.path.isdir(self.root):
            raise SandboxError("root is not a directory: %s" % self.root)
        _marker_ok(self.root)
        st = os.lstat(self.root)
        self._ident = (st.st_dev, st.st_ino)

    @classmethod
    def open(cls, root):
        return cls(root)

    @property
    def path(self):
        """Alias of .root (the real absolute path of the root)."""
        return self.root

    def abs(self, relpath):
        """Alias of resolve()."""
        return self.resolve(relpath)

    def _check_root(self):
        try:
            st = os.lstat(self.root)
        except OSError:
            raise SandboxError("root changed or disappeared: %s" % self.root)
        if (st.st_dev, st.st_ino) != self._ident or not _stat.S_ISDIR(st.st_mode):
            raise SandboxError("root changed: %s" % self.root)

    # -- internals ----------------------------------------------------------
    def _split(self, relpath):
        if not isinstance(relpath, (str, os.PathLike)):
            raise SandboxError("path must be str or PathLike")
        p = os.fspath(relpath)
        if isinstance(p, bytes):
            raise SandboxError("path must be a str")
        if "\0" in p:
            raise SandboxError("NUL byte in path")
        if "\\" in p:
            raise SandboxError("backslash in path: %r" % p)
        if len(p) > MAX_PATH:
            raise SandboxError("path too long")
        if os.path.isabs(p):
            # Absolute paths are accepted only when they lie inside the root,
            # judged lexically, before any symlink is followed.
            if ".." in p.split("/"):
                raise SandboxError("'..' in path: %r" % p)
            norm = os.path.normpath(p)
            if norm.startswith("//"):  # POSIX keeps a leading double slash
                norm = "/" + norm.lstrip("/")
            if not _inside(norm, self.root):
                raise SandboxError("absolute path outside the root: %r" % p)
            p = os.path.relpath(norm, self.root)
        parts = [c for c in p.split("/") if c not in ("", ".")]
        if ".." in parts:
            raise SandboxError("'..' in path: %r" % p)
        return parts

    def _walk(self, parts, follow_last):
        """Resolve `parts` under the root hop by hop. Returns the resolved path
        of the parent plus, when follow_last is False, the unresolved last name."""
        cur = self.root
        pending = list(parts)
        hops = 0
        last_name = None
        if not follow_last and pending:
            last_name = pending.pop()
        while pending:
            name = pending.pop(0)
            if name in ("", "."):
                continue
            if name == "..":
                if cur == self.root:
                    raise SandboxError("symlink target climbs above the root")
                cur = os.path.dirname(cur)
                continue
            nxt = os.path.join(cur, name)
            try:
                is_link = os.path.islink(nxt)
            except OSError as e:
                raise SandboxError("cannot examine %r: %s" % (nxt, e))
            if not is_link:
                cur = nxt
                continue
            hops += 1
            if hops > MAX_LINK_HOPS:
                raise SandboxError("too many symlinks (loop?) at %r" % nxt)
            try:
                target = os.readlink(nxt)
            except OSError as e:
                raise SandboxError("cannot read symlink %r: %s" % (nxt, e))
            if "\0" in target:
                raise SandboxError("NUL in symlink target")
            if os.path.isabs(target):
                t = os.path.normpath(target)
                if t.startswith("//"):
                    t = "/" + t.lstrip("/")
                if ".." in target.split("/") and not _inside(t, self.root):
                    raise SandboxError("symlink %r escapes the root" % nxt)
                if not _inside(t, self.root):
                    raise SandboxError("symlink %r points outside the root: %r"
                                       % (nxt, target))
                rest = [c for c in os.path.relpath(t, self.root).split("/")
                        if c not in ("", ".")]
                cur = self.root
                pending = rest + pending
            else:
                pending = [c for c in target.split("/") if c not in ("", ".")] + pending
                # relative targets start from the directory holding the link
        if not _inside(cur, self.root):
            raise SandboxError("path leaves the root: %r" % cur)
        return cur, last_name

    # -- public API ---------------------------------------------------------
    def resolve(self, relpath, check_target=True):
        """Return the absolute path for `relpath` under the root, or raise.

        check_target=False skips the check of where a final symlink points. Only
        for operations that act on the link itself and never follow it (remove,
        rmtree, rename, lstat); the parent chain is always checked."""
        self._check_root()
        _marker_ok(self.root)  # the marker must still be there
        parts = self._split(relpath)
        if not parts:
            return self.root
        parent, last = self._walk(parts, follow_last=False)
        out = os.path.join(parent, last)
        # If the last component is a symlink, its target must stay inside.
        if check_target and os.path.islink(out):
            rel_out = os.path.relpath(out, self.root)
            self._walk([c for c in rel_out.split("/")], follow_last=True)
        if not _inside(out, self.root):
            raise SandboxError("path leaves the root: %r" % out)
        return out

    def check_link(self, relpath, target):
        """Refuse a symlink at `relpath` -> `target` that would leave the root."""
        if not isinstance(target, str) or "\0" in target or not target:
            raise SandboxError("bad symlink target")
        if "\\" in target:
            raise SandboxError("backslash in symlink target")
        link = self.resolve(relpath)
        if os.path.isabs(target):
            t = os.path.normpath(target)
            if t.startswith("//"):
                t = "/" + t.lstrip("/")
            if not _inside(t, self.root):
                raise SandboxError("symlink target outside the root: %r" % target)
            start = t
            rest = []
        else:
            start = os.path.dirname(link)
            rest = target.split("/")
        depth = os.path.relpath(start, self.root)
        stack = [] if depth == "." else depth.split("/")
        for c in rest:
            if c in ("", "."):
                continue
            if c == "..":
                if not stack:
                    raise SandboxError("symlink target climbs above the root: %r"
                                       % target)
                stack.pop()
            else:
                stack.append(c)
        # Also resolve the textual result through existing links in the tree.
        self._walk(stack, follow_last=True)
        return True

    # -- file operations ----------------------------------------------------
    def _follow(self, relpath):
        """Fully resolved path (last symlink followed), still inside the root."""
        out = self.resolve(relpath)
        if os.path.islink(out):
            parts = [c for c in os.path.relpath(out, self.root).split("/")]
            cur, _ = self._walk(parts, follow_last=True)
            return cur
        return out

    def makedirs(self, path, mode=0o755):
        os.makedirs(self.resolve(path), mode=mode, exist_ok=True)

    def lstat(self, path):
        return os.lstat(self.resolve(path, check_target=False))

    def exists(self, path):
        return os.path.exists(self._follow(path))

    def isdir(self, path):
        return os.path.isdir(self._follow(path))

    def listdir(self, path):
        return sorted(os.listdir(self._follow(path)))

    def read_bytes(self, path):
        with open(self._follow(path), "rb") as f:
            return f.read()

    def read_text(self, path, encoding="utf-8"):
        return self.read_bytes(path).decode(encoding)

    def fsync_dir(self, path):
        d = self._follow(path)
        fd = os.open(d, os.O_RDONLY | getattr(os, "O_DIRECTORY", 0))
        try:
            os.fsync(fd)
        finally:
            os.close(fd)

    def remove(self, path):
        target = self.resolve(path, check_target=False)
        if target == self.root or target == os.path.join(self.root, MARKER):
            raise SandboxError("refusing to remove the root or its marker")
        if os.path.isdir(target) and not os.path.islink(target):
            os.rmdir(target)
        else:
            os.remove(target)

    def rmtree(self, path):
        target = self.resolve(path, check_target=False)
        if target == self.root or target == os.path.join(self.root, MARKER):
            raise SandboxError("refusing to remove the root or its marker")
        if os.path.islink(target):
            os.remove(target)
            return
        shutil.rmtree(target)

    def rename(self, src, dst):
        a = self.resolve(src, check_target=False)
        b = self.resolve(dst, check_target=False)
        if self.root in (a, b) or os.path.join(self.root, MARKER) in (a, b):
            raise SandboxError("refusing to rename the root or its marker")
        os.rename(a, b)
        for d in {os.path.dirname(a), os.path.dirname(b)}:
            fd = os.open(d, os.O_RDONLY | getattr(os, "O_DIRECTORY", 0))
            try:
                os.fsync(fd)
            finally:
                os.close(fd)

    @contextlib.contextmanager
    def open_write_atomic(self, path, mode=0o644):
        target = self.resolve(path)
        if target == self.root or os.path.isdir(target) and not os.path.islink(target):
            raise SandboxError("not a file path: %r" % path)
        d = os.path.dirname(target)
        # the directory itself must not have been reached through an escape
        self.resolve(os.path.relpath(d, self.root))
        os.makedirs(d, exist_ok=True)
        tmp = os.path.join(d, ".%s.axtmp.%d" % (os.path.basename(target), os.getpid()))
        fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, mode)
        f = os.fdopen(fd, "wb")
        try:
            yield f
            f.flush()
            os.fchmod(f.fileno(), mode)
            os.fsync(f.fileno())
            f.close()
            self._check_root()
            os.rename(tmp, target)
            dfd = os.open(d, os.O_RDONLY | getattr(os, "O_DIRECTORY", 0))
            try:
                os.fsync(dfd)
            finally:
                os.close(dfd)
        except BaseException:
            try:
                f.close()
            except OSError:
                pass
            try:
                os.unlink(tmp)
            except OSError:
                pass
            raise


Root = Sandbox  # alias used by axtxn: Root(path), .abs(rel), .path


def rooted(path):
    """Map a root-relative path with a leading slash to a relative one."""
    if not isinstance(path, str):
        raise SandboxError("path must be a str")
    return path.lstrip("/")


def main(argv):
    """Tiny CLI for humans: axsandbox.py init ROOT | resolve ROOT PATH"""
    if len(argv) >= 3 and argv[1] == "init":
        print(init_root(argv[2]))
        return 0
    if len(argv) == 4 and argv[1] == "resolve":
        print(Sandbox(argv[2]).resolve(argv[3]))
        return 0
    print(main.__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv))
    except SandboxError as e:
        print("axsandbox: refused: %s" % e, file=sys.stderr)
        sys.exit(1)
