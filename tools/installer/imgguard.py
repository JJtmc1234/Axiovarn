#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""imgguard: output-path refusal for mkimage (T038 stage 1, image FILES only).

Refuses /dev, /sys, /proc and /run on the resolved path. Decides from lstat alone. A device node, FIFO or socket is never opened, not even
to look at it. Existing files are inspected through an O_PATH descriptor first
(O_PATH opens nothing), compared by dev+inode, and only then reopened.

Write sites in this module (this file is itself the guard) and the checks that precede each:
  1. open_image_output, os.open(O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW): creates a NEW file. Preceded by
     _check_path (type, NUL, directory names, parent realpath, /dev) and an lstat that found nothing.
     O_EXCL|O_NOFOLLOW refuse an existing name or symlink; fstat must say regular file.
  2. open_image_output, os.open(O_PATH|O_NOFOLLOW): opens nothing (no write). Preceded by _check_path,
     lstat kind check (device/FIFO/socket/dir/symlink refused), st_nlink <= 1, and overwrite=True.
  3. open_image_output, os.open(/proc/self/fd/N, O_RDWR|O_NONBLOCK): preceded by all of 2 plus the O_PATH
     fstat: regular file and same dev+inode as lstat.
  4. open_image_output, os.ftruncate(fd, 0): preceded by all of 3 plus fstat on the new fd (regular, same
     dev+inode, st_nlink <= 1) and "empty or marker at MARKER_OFFSET".
  5. stamp_marker, os.pwrite(fd, IMAGE_MARKER, MARKER_OFFSET): writes only through an fd that
     open_image_output returned, so it has passed the checks above.
  check_still_same performs no write: lstat only (kind, regular, dev+inode, st_nlink <= 1).

Host-tested only.
"""
import os
import stat

IMAGE_MARKER = b"AXIOVARN-IMAGE-V1\n"
MARKER_OFFSET = 0x10000          # 64 KiB: in the gap before the first 1 MiB partition

# Refused on the RESOLVED path whatever the privileges of the caller (root would otherwise differ).
FORBIDDEN_TOPS = ("/dev", "/sys", "/proc", "/run")

O_PATH = getattr(os, "O_PATH", 0o10000000)


class ImgGuardError(Exception):
    def __init__(self, code, msg):
        super().__init__("%s: %s" % (code, msg))
        self.code = code


def _kind(mode):
    for fn, name in ((stat.S_ISBLK, "DEVICE"), (stat.S_ISCHR, "DEVICE"), (stat.S_ISFIFO, "FIFO"),
                     (stat.S_ISSOCK, "SOCKET"), (stat.S_ISDIR, "DIRECTORY"), (stat.S_ISLNK, "SYMLINK")):
        if fn(mode):
            return name
    return None


def _check_path(path):
    if not isinstance(path, (str, bytes, os.PathLike)):
        raise ImgGuardError("BAD_PATH", "path must be a string")
    path = os.fspath(path)
    if isinstance(path, bytes):
        try:
            path = os.fsdecode(path)
        except Exception:
            raise ImgGuardError("BAD_PATH", "undecodable path")
    if not path or "\0" in path:
        raise ImgGuardError("BAD_PATH", "empty path or NUL byte")
    if path.endswith("/") or os.path.basename(path) in ("", ".", ".."):
        raise ImgGuardError("DIRECTORY", "path names a directory")
    # Absolute first (no lexical '..' collapsing, the kernel's meaning is kept), then
    # resolve every symlink in the PARENT; the final component is joined unresolved.
    if not os.path.isabs(path):
        path = os.path.join(os.getcwd(), path)
    parent = os.path.realpath(os.path.dirname(path))
    if parent.startswith("//"):
        parent = "/" + parent.lstrip("/")
    resolved = os.path.join(parent, os.path.basename(path))
    for top in FORBIDDEN_TOPS:
        if resolved == top or resolved.startswith(top + "/"):
            raise ImgGuardError("DEV_PATH", "output under %s refused" % top)
    return resolved


def resolve_output_path(path):
    """The absolute, parent-resolved path every other function here operates on."""
    return _check_path(path)


def _has_marker(fd):
    try:
        return os.pread(fd, len(IMAGE_MARKER), MARKER_OFFSET) == IMAGE_MARKER
    except OSError:
        return False


def open_image_output(path, overwrite=False):
    """Return (fd, (st_dev, st_ino)) for a regular image file we may write.

    New file: created O_EXCL, mode 0600. Existing file: refused unless overwrite is
    True and the file is empty or carries IMAGE_MARKER. Anything that is not a
    regular file is refused by stat, without being opened."""
    path = _check_path(path)
    try:
        st = os.lstat(path)
    except FileNotFoundError:
        st = None
    except OSError as e:
        raise ImgGuardError("BAD_PATH", "lstat failed: %s" % e.strerror)
    if st is None:
        try:
            fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW | os.O_CLOEXEC, 0o600)
        except OSError as e:
            raise ImgGuardError("RACE" if e.errno in (17, 40) else "BAD_PATH", "create failed: %s" % e.strerror)
        fst = os.fstat(fd)
        if not stat.S_ISREG(fst.st_mode):
            os.close(fd)
            raise ImgGuardError("NOT_REGULAR", "created object is not a regular file")
        return fd, (fst.st_dev, fst.st_ino)
    k = _kind(st.st_mode)
    if k:
        raise ImgGuardError(k, "refused: %s" % k.lower())
    if not stat.S_ISREG(st.st_mode):
        raise ImgGuardError("NOT_REGULAR", "not a regular file")
    if st.st_nlink > 1:
        raise ImgGuardError("HARDLINK", "existing file has %d links; refused" % st.st_nlink)
    ident = (st.st_dev, st.st_ino)
    if not overwrite:
        raise ImgGuardError("EXISTS", "exists; overwrite needs the explicit flag")
    # O_PATH opens nothing: safe even if the node was swapped for a device since lstat.
    pfd = os.open(path, O_PATH | os.O_NOFOLLOW | os.O_CLOEXEC)
    try:
        pst = os.fstat(pfd)
        if not stat.S_ISREG(pst.st_mode) or (pst.st_dev, pst.st_ino) != ident:
            raise ImgGuardError("RACE", "object changed after lstat")
        fd = os.open("/proc/self/fd/%d" % pfd, os.O_RDWR | os.O_CLOEXEC | os.O_NONBLOCK)
    finally:
        os.close(pfd)
    try:
        fst = os.fstat(fd)
        if not stat.S_ISREG(fst.st_mode) or (fst.st_dev, fst.st_ino) != ident:
            raise ImgGuardError("RACE", "object changed after open")
        if fst.st_nlink > 1:
            raise ImgGuardError("HARDLINK", "link count rose before open; refused")
        if fst.st_size != 0 and not _has_marker(fd):
            raise ImgGuardError("NOT_IMAGE", "existing non-empty file without image marker")
        os.ftruncate(fd, 0)
    except BaseException:
        os.close(fd)
        raise
    return fd, ident


def stamp_marker(fd):
    os.pwrite(fd, IMAGE_MARKER, MARKER_OFFSET)


def check_still_same(path, ident):
    """lstat recheck (no open) before handing the path to an external tool."""
    path = _check_path(path)
    try:
        st = os.lstat(path)
    except OSError:
        raise ImgGuardError("RACE", "output vanished")
    k = _kind(st.st_mode)
    if k or not stat.S_ISREG(st.st_mode) or (st.st_dev, st.st_ino) != tuple(ident) or st.st_nlink > 1:
        raise ImgGuardError(k or "RACE", "output changed since creation")
