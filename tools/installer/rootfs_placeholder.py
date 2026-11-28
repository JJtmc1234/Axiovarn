#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""rootfs_placeholder: write and check the stage 1 rootfs PLACEHOLDER partition (T038, L09-W03).

Image FILES only. Fail-closed like espdeploy: writing needs the imgguard IMAGE_MARKER. Refuses /dev, /sys, /proc, symlinks and non-regular files, and refuses a range
that does not match the image's own GPT entry for partition 3 (type ROOT_TYPE_GUID). Writes only the
4096-byte header block and the 16-byte tail sentinel inside that partition. See docs/installer/15-stage1-layout.md.
"""
import os, stat, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import detect  # noqa: E402  (T015 read-only detection, same directory)
import imgguard  # noqa: E402  (W04, hard dependency, no fallback: gives IMAGE_MARKER and MARKER_OFFSET)

SECTOR = 512
ROOT_TYPE_GUID = "7F25C547-6C7D-4307-8637-B347D81CE3BA"
GPT_NAME = "ROOT"
MAGIC = b"AXIOVARN-ROOTFS\0"
TEXT = b"placeholder=1\nversion=1\nlabel=axiovarn-root\n"
SENTINEL = b"AXV-ROOTFS-END!!"
HEADER_BLOCK = 4096
MIN_BYTES = 8 << 20
INDEX = 3


def header_block():
    b = MAGIC + TEXT
    return b + b"\0" * (HEADER_BLOCK - len(b))


def _ident(path_or_fd):
    st = os.fstat(path_or_fd) if isinstance(path_or_fd, int) else os.lstat(path_or_fd)
    return (st.st_dev, st.st_ino)


def _read_marker(ap):
    """Read the image marker without ever opening a non-regular object (same pattern as espdeploy): O_PATH open
    opens nothing, fstat must be a regular file with the lstat dev+inode, then reopen via /proc/self/fd and fstat again."""
    st = os.lstat(ap)
    pfd = os.open(ap, getattr(os, "O_PATH", 0o10000000) | os.O_NOFOLLOW | os.O_CLOEXEC)
    try:
        pst = os.fstat(pfd)
        if not stat.S_ISREG(pst.st_mode) or (pst.st_dev, pst.st_ino) != (st.st_dev, st.st_ino):
            raise ValueError("image changed while being checked")
        fd = os.open("/proc/self/fd/%d" % pfd, os.O_RDONLY | os.O_CLOEXEC | os.O_NONBLOCK)
    finally:
        os.close(pfd)
    try:
        fst = os.fstat(fd)
        if not stat.S_ISREG(fst.st_mode) or (fst.st_dev, fst.st_ino) != (st.st_dev, st.st_ino):
            raise ValueError("image changed while being checked")
        return os.pread(fd, len(imgguard.IMAGE_MARKER), imgguard.MARKER_OFFSET)
    finally:
        os.close(fd)


def _range(path, partition, require_marker=False):
    """Validate (path, partition dict) against the image's own GPT; return (abs path, start, size, ident).
    require_marker: refuse unless the file carries imgguard.IMAGE_MARKER (writers always set it)."""
    ap = detect.check_path(path)
    ident = _ident(ap)
    if require_marker and _read_marker(ap) != imgguard.IMAGE_MARKER:
        raise ValueError("refusing to write: file does not carry the Axiovarn image marker")
    try:
        start = int(partition["start_byte"])
        size = int(partition["size_bytes"])
    except (KeyError, TypeError, ValueError):
        raise ValueError("partition needs integer start_byte and size_bytes")
    if "first_lba" in partition and "last_lba" in partition:
        if start != partition["first_lba"] * SECTOR or size != (partition["last_lba"] - partition["first_lba"] + 1) * SECTOR:
            raise ValueError("partition dict is inconsistent (bytes vs lba)")
    if start <= 0 or start % SECTOR or size % SECTOR:
        raise ValueError("start/size must be sector aligned and start > 0")
    if size < MIN_BYTES:
        raise ValueError(f"placeholder partition below {MIN_BYTES} bytes")
    if start + size > os.path.getsize(ap):
        raise ValueError("partition range lies outside the image file")
    r = detect.detect(ap, protected_serials=())
    if r.get("table") != "gpt" or r.get("status") not in ("OK",):
        raise ValueError(f"image GPT is not clean (status {r.get('status')})")
    hit = [p for p in r["partitions"] if p["index"] == INDEX]
    if not hit:
        raise ValueError("image has no partition 3")
    p = hit[0]
    if p["type_guid"] != ROOT_TYPE_GUID:
        raise ValueError("partition 3 does not carry the rootfs placeholder type GUID")
    if p["start_lba"] * SECTOR != start or (p["end_lba"] - p["start_lba"] + 1) * SECTOR != size:
        raise ValueError("range does not match the GPT entry of partition 3")
    return ap, start, size, ident


def root_populate(path, partition, ident=None):
    """Write the placeholder. Fail-closed: the file must carry the image marker, must be the regular file whose
    (st_dev, st_ino) is `ident` when the caller (mkimage Layout.ident) gives one, and must still be that same
    inode when opened. Pattern as espdeploy/imgguard: O_PATH|O_NOFOLLOW open (opens nothing), fstat S_ISREG plus
    inode, then reopen through /proc/self/fd/N for writing, fstat again. Nothing is opened for writing before
    those checks pass. NARROWS the name-swap window, does not close it (the first step still resolves the name)."""
    ap, start, size, validated = _range(path, partition, require_marker=True)
    if ident is not None:
        try:
            imgguard.check_still_same(ap, ident)
        except imgguard.ImgGuardError as e:
            raise ValueError(f"image changed since creation: {e}")
        if tuple(ident) != validated:
            raise ValueError("image is not the file mkimage created (inode mismatch); nothing written")
    pfd = os.open(ap, getattr(os, "O_PATH", 0o10000000) | os.O_NOFOLLOW | os.O_CLOEXEC)
    try:
        pst = os.fstat(pfd)
        if not stat.S_ISREG(pst.st_mode) or (pst.st_dev, pst.st_ino) != validated:
            raise ValueError("image file changed between validation and write; nothing written")
        fd = os.open("/proc/self/fd/%d" % pfd, os.O_WRONLY | os.O_CLOEXEC | os.O_NONBLOCK)
    finally:
        os.close(pfd)
    try:
        fst = os.fstat(fd)
        if not stat.S_ISREG(fst.st_mode) or (fst.st_dev, fst.st_ino) != validated:
            raise ValueError("image file changed between validation and write; nothing written")
        os.pwrite(fd, header_block(), start)
        os.pwrite(fd, SENTINEL, start + size - len(SENTINEL))
    finally:
        os.close(fd)


def check(path, partition):
    """Return a list of problems (empty = placeholder intact). Read-only. Checks header block and tail only."""
    try:
        ap, start, size, _ident_unused = _range(path, partition)
    except (ValueError, detect.DetectError) as e:
        return [str(e)]
    with detect.ReadOnlyImage(ap) as img:
        hb = img.read(start, HEADER_BLOCK)
        tail = img.read(start + size - len(SENTINEL), len(SENTINEL))
    probs = []
    if hb[:16] != MAGIC:
        probs.append("magic mismatch")
    if hb != header_block():
        probs.append("header block differs from the expected 4096 bytes")
    if tail != SENTINEL:
        probs.append("tail sentinel missing (shrunk or overrun)")
    return probs


def main(argv):
    import argparse, json
    ap = argparse.ArgumentParser(description="check a stage 1 image's rootfs placeholder (read-only)")
    ap.add_argument("image")
    a = ap.parse_args(argv)
    try:
        r = detect.detect(a.image, protected_serials=())
        p = [x for x in r["partitions"] if x["index"] == INDEX][0]
        part = {"start_byte": p["start_lba"] * SECTOR, "size_bytes": p["size_bytes"]}
        probs = check(a.image, part)
    except (detect.DetectError, IndexError, ValueError) as e:
        print(f"rootfs_placeholder: {e}", file=sys.stderr)
        return 2
    print(json.dumps({"problems": probs}))
    return 1 if probs else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
