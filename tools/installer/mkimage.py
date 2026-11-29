#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""mkimage: create an Axiovarn stage-1 installer disk IMAGE FILE (never a device).

Stage 1 core: sparse image file, GPT layout via sgdisk, image marker.
Population of the ESP, BIOS boot code and the rootfs placeholder is done by
other modules through the `steps` hook (see run_steps).

Safety rules (T015 INV-19, INV-40, T038 brief):
  * Output path decisions come from imgguard.open_image_output only. This
    module never opens a path itself with write flags.
  * imgguard.check_still_same(path, ident) runs before every external tool.
  * No sudo, no mount, no loop devices. Only sgdisk is run here.

TOCTOU status (honest): sgdisk is run on /proc/self/fd/N with the fd we opened, so it works on
that inode even if the name is swapped after the check (host-tested: the tool's own output names
the fd path). That window is CLOSED for sgdisk only. The population steps (mtools, limine in
W02's espdeploy, W03's rootfs_placeholder) are handed the PATH; for them imgguard.check_still_same
runs immediately before each tool, which NARROWS the window but does not close it. Do not claim
more than that. Tools are resolved once to absolute paths and reported in Layout.tools.
AXIOVARN_SGDISK is an INTENTIONAL, user-controlled override: it names the sgdisk binary to run
(absolute, executable file, no PATH search) and is the user's responsibility, not a guard bypass.
"""
import argparse
import json
import os
import re
import shutil
import stat
import subprocess
import sys
from dataclasses import dataclass, field, asdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

SECTOR = 512
MIB = 1024 * 1024
ALIGN_SECTORS = MIB // SECTOR           # 2048
TAIL_RESERVE = MIB                      # room for the backup GPT, kept free
MAX_IMAGE_BYTES = 64 * 1024 * MIB       # sanity cap, sparse anyway
MIN_ESP_MIB = 34                        # L09 ruling: 1 MiB margin over the hard FAT32 floor of 33 MiB
MIN_ROOT_MIB = 8
BIOS_MIB = 1

# type codes accepted by sgdisk; the GUIDs are what verifiers should check
TYPE_ESP = ("ef00", "C12A7328-F81F-11D2-BA4B-00A0C93EC93B")
TYPE_BIOS = ("ef02", "21686148-6449-6E6F-744E-656564454649")
# Rootfs placeholder type GUID: made up, random, used by no real OS (W03,
# docs/installer/15-stage1-layout.md). sgdisk accepts the GUID directly.
TYPE_ROOT = ("7F25C547-6C7D-4307-8637-B347D81CE3BA", "7F25C547-6C7D-4307-8637-B347D81CE3BA")

NAME_ESP = "ESP"
NAME_BIOS = "BIOSBOOT"
NAME_ROOT = "ROOT"


class MkimageError(Exception):
    """Refusal or failure with a short code and a message."""

    def __init__(self, code, msg):
        super().__init__("%s: %s" % (code, msg))
        self.code = code


@dataclass
class Partition:
    index: int
    name: str
    type_code: str
    type_guid: str
    first_lba: int
    last_lba: int

    @property
    def start_byte(self):
        return self.first_lba * SECTOR

    @property
    def size_bytes(self):
        return (self.last_lba - self.first_lba + 1) * SECTOR

    def as_dict(self):
        return {"index": self.index, "name": self.name, "type": self.type_guid,
                "start_byte": self.start_byte, "size_bytes": self.size_bytes,
                "first_lba": self.first_lba, "last_lba": self.last_lba}


@dataclass
class Layout:
    path: str
    size_bytes: int
    disk_guid: str
    partitions: list = field(default_factory=list)
    ident: tuple = None
    tools: dict = field(default_factory=dict)

    def part(self, name):
        for p in self.partitions:
            if p.name == name:
                return p
        raise KeyError(name)

    def to_json(self):
        d = {
            "path": self.path,
            "size_bytes": self.size_bytes,
            "disk_guid": self.disk_guid,
            "tools": self.tools,
            "partitions": [
                dict(asdict(p), start_byte=p.start_byte, size_bytes=p.size_bytes)
                for p in self.partitions
            ],
        }
        return json.dumps(d, indent=2, sort_keys=True)


def plan_layout(esp_mib, root_mib, size_bytes=None):
    """Pure function: compute (size_bytes, [Partition...]) with 1 MiB alignment.

    Order (L09 decision via W03): p1 BIOSBOOT, p2 ESP, p3 ROOT. No I/O.
    """
    for label, val, lo in (("esp_mib", esp_mib, MIN_ESP_MIB), ("root_mib", root_mib, MIN_ROOT_MIB)):
        if not isinstance(val, int) or isinstance(val, bool) or val < lo:
            raise MkimageError("BAD_SIZE", "%s must be an integer >= %d" % (label, lo))
    used = (esp_mib + BIOS_MIB + root_mib) * MIB
    need = MIB + used + TAIL_RESERVE        # 1 MiB head gap, partitions, tail
    if size_bytes is None:
        size_bytes = need
    if not isinstance(size_bytes, int) or isinstance(size_bytes, bool):
        raise MkimageError("BAD_SIZE", "size must be an integer number of bytes")
    if size_bytes % MIB:
        raise MkimageError("BAD_SIZE", "size must be a multiple of 1 MiB (it is not rounded)")
    if size_bytes > MAX_IMAGE_BYTES:
        raise MkimageError("BAD_SIZE", "size exceeds the %d GiB cap" % (MAX_IMAGE_BYTES // (1024 * MIB)))
    if size_bytes < need:
        raise MkimageError("BAD_SIZE", "size %d is below the %d bytes the layout needs" % (size_bytes, need))
    parts = []
    lba = ALIGN_SECTORS
    for idx, (name, code, guid, mib) in enumerate(
        (
            (NAME_BIOS, TYPE_BIOS[0], TYPE_BIOS[1], BIOS_MIB),
            (NAME_ESP, TYPE_ESP[0], TYPE_ESP[1], esp_mib),
            (NAME_ROOT, TYPE_ROOT[0], TYPE_ROOT[1], root_mib),
        ),
        start=1,
    ):
        n = mib * ALIGN_SECTORS
        parts.append(Partition(idx, name, code, guid, lba, lba + n - 1))
        lba += n
    return size_bytes, parts


def resolve_tool(name):
    """Resolve an external tool to an absolute path once. AXIOVARN_<NAME> (upper case) overrides PATH.

    The resolved path is reported in Layout.tools so a run is not silently PATH dependent.
    """
    env = os.environ.get("AXIOVARN_" + name.upper())
    if env:
        if not (os.path.isabs(env) and os.path.isfile(env) and os.access(env, os.X_OK)):
            raise MkimageError("MISSING_TOOL", "AXIOVARN_%s=%r is not an absolute executable file" % (name.upper(), env))
        return env
    p = shutil.which(name)
    if not p:
        raise MkimageError("MISSING_TOOL", "%s not found in PATH, install it (no fallback)" % name)
    return os.path.abspath(p)


def _run(guard, path, ident, argv, timeout=60, fd=None):
    """Run one external tool on the image after re-checking the path identity.

    If fd is given, the tool must name the image as FD_PATH (a placeholder string). It is replaced
    by /proc/self/fd/N and fd is passed to the child (pass_fds), so the tool works on the exact
    inode we opened even if the name is swapped after the check.
    """
    guard.check_still_same(path, ident)
    env = dict(os.environ, LC_ALL="C")
    kw = {}
    if fd is not None:
        argv = [("/proc/self/fd/%d" % fd) if a is FD_PATH else a for a in argv]
        kw["pass_fds"] = (fd,)
    try:
        r = subprocess.run(argv, capture_output=True, text=True, timeout=timeout, env=env, shell=False, **kw)
    except subprocess.TimeoutExpired:
        raise MkimageError("TOOL_TIMEOUT", "%s timed out after %ds" % (argv[0], timeout))
    if r.returncode != 0:
        raise MkimageError("TOOL_FAILED", "%s exit %d: %s" % (argv[0], r.returncode, (r.stderr or r.stdout).strip()[:300]))
    return r.stdout


FD_PATH = object()   # placeholder for "the image, via the pinned fd"


def parse_sgdisk_info(text):
    """Parse `sgdisk -i N` output into a dict (type_guid, first, last, name, part_guid)."""
    d = {}
    for line in text.splitlines():
        if line.startswith("Partition GUID code:"):
            d["type_guid"] = line.split(":", 1)[1].split()[0].upper()
        elif line.startswith("Partition unique GUID:"):
            d["part_guid"] = line.split(":", 1)[1].strip().upper()
        elif line.startswith("First sector:"):
            d["first"] = int(line.split(":", 1)[1].split()[0])
        elif line.startswith("Last sector:"):
            d["last"] = int(line.split(":", 1)[1].split()[0])
        elif line.startswith("Partition name:"):
            d["name"] = line.split(":", 1)[1].strip().strip("'")
    return d


def parse_disk_guid(text):
    for line in text.splitlines():
        if line.startswith("Disk identifier (GUID):"):
            return line.split(":", 1)[1].strip().upper()
    return ""


def create_image(path, size_bytes=None, esp_mib=1024, root_mib=64, overwrite=False, disk_guid=None, guard=None):
    """Create the image file and its GPT. Returns a Layout.

    guard is the imgguard module (injectable for tests). Raises MkimageError or
    imgguard.ImgGuardError. Sizes are validated before any file is created or
    truncated. A failed run leaves the (marker-stamped) file in place and does
    not delete anything.
    """
    if guard is None:
        import imgguard as guard
    size, parts = plan_layout(esp_mib, root_mib, size_bytes)
    if disk_guid and not re.fullmatch(r"[0-9A-Fa-f]{8}(-[0-9A-Fa-f]{4}){3}-[0-9A-Fa-f]{12}", disk_guid):
        raise MkimageError("BAD_GUID", "disk guid is not a GUID")      # before any file is touched
    sgdisk = resolve_tool("sgdisk")   # fail loudly before touching anything
    if not hasattr(guard, "resolve_output_path"):
        raise MkimageError("BAD_GUARD", "the guard module lacks resolve_output_path; refusing to run unresolved")
    path = guard.resolve_output_path(path)       # absolute, parent-resolved: never starts with "-"
    fd, ident = guard.open_image_output(path, overwrite=overwrite)
    try:
        os.ftruncate(fd, 0)           # sparse: truncate down then up
        os.ftruncate(fd, size)
        guard.stamp_marker(fd)
        argv = [sgdisk, "--clear", "--set-alignment=2048"]
        if disk_guid:
            argv += ["--disk-guid=%s" % disk_guid]
        for p in parts:
            argv += [
                "--new=%d:%d:%d" % (p.index, p.first_lba, p.last_lba),
                "--typecode=%d:%s" % (p.index, p.type_code),
                "--change-name=%d:%s" % (p.index, p.name),
            ]
        # sgdisk works on /proc/self/fd/N (the inode we opened), not on the name
        _run(guard, path, ident, argv + ["--", FD_PATH], fd=fd)
        guid = parse_disk_guid(_run(guard, path, ident, [sgdisk, "--print", "--", FD_PATH], fd=fd))
        for p in parts:
            info = parse_sgdisk_info(_run(guard, path, ident, [sgdisk, "--info=%d" % p.index, "--", FD_PATH], fd=fd))
            got = (info.get("type_guid"), info.get("first"), info.get("last"), info.get("name"))
            want = (p.type_guid.upper(), p.first_lba, p.last_lba, p.name)
            if got != want:
                raise MkimageError("VERIFY_FAILED", "partition %d is %r, plan says %r" % (p.index, got, want))
        verify_marker(path, guard, fd=fd)
    finally:
        os.close(fd)
    guard.check_still_same(path, ident)
    return Layout(path=path, size_bytes=size, disk_guid=guid or "", partitions=parts, ident=ident,
                  tools={"sgdisk": sgdisk})


def verify_marker(path, guard, fd=None, ident=None):
    """Read-only check that the image marker survived a tool. Never opens a non-regular file.

    Either fd (the pinned descriptor we hold) or ident (st_dev, st_ino from the guard) is required.
    There is no plain by-name open. Without fd: open the name O_PATH|O_NOFOLLOW (this opens
    nothing, so a device swapped in after the guard's lstat is never opened), fstat it, require
    S_ISREG and the same dev/ino as ident, and only then re-open it read-only via /proc/self/fd/N.
    With a write-only fd the same re-open through /proc/self/fd/N is used.
    """
    n = len(guard.IMAGE_MARKER)
    if fd is None and ident is None:
        raise MkimageError("BAD_CALL", "verify_marker needs the pinned fd or the guard ident")
    pfd = None
    try:
        if fd is not None:
            src = "/proc/self/fd/%d" % fd
        else:
            pfd = os.open(path, getattr(os, "O_PATH", 0o10000000) | os.O_NOFOLLOW | os.O_CLOEXEC)
            st = os.fstat(pfd)
            if not stat.S_ISREG(st.st_mode):
                raise MkimageError("NOT_REGULAR", "image path is no longer a regular file")
            if (st.st_dev, st.st_ino) != tuple(ident):
                raise MkimageError("RACE", "image path now names a different file")
            src = "/proc/self/fd/%d" % pfd
        rfd = os.open(src, os.O_RDONLY | os.O_NONBLOCK | os.O_CLOEXEC)
        try:
            if not stat.S_ISREG(os.fstat(rfd).st_mode):
                raise MkimageError("NOT_REGULAR", "image path is no longer a regular file")
            got = os.pread(rfd, n, guard.MARKER_OFFSET)
        finally:
            os.close(rfd)
    finally:
        if pfd is not None:
            os.close(pfd)
    if got != guard.IMAGE_MARKER:
        raise MkimageError("MARKER_LOST", "image marker missing at offset 0x%x" % guard.MARKER_OFFSET)


def run_steps(layout, steps, guard=None):
    """Run population steps (W02 ESP, W02 BIOS, W03 root) in order.

    Each step is a callable step(path, layout). The guard re-check runs before
    each one; a step must itself re-check before each external tool it starts.
    """
    if guard is None:
        import imgguard as guard
    for step in steps:
        guard.check_still_same(layout.path, layout.ident)
        step(layout.path, layout)
    guard.check_still_same(layout.path, layout.ident)    # lstat first, then a safe open
    verify_marker(layout.path, guard, ident=layout.ident)


def _need_module(name):
    try:
        return __import__(name)
    except ImportError as e:
        raise MkimageError("MISSING_MODULE", "%s is not importable (%s); no fallback" % (name, e))


def build_image(path, kernel, limine_conf, size_bytes=None, esp_mib=1024, root_mib=64, overwrite=False,
                disk_guid=None, initramfs=None, limine_dir=None, guard=None):
    """Full stage-1 image: GPT, ESP files (W02 espdeploy), BIOS install, rootfs placeholder (W03).

    Order: sgdisk, populate_esp, bios_install, root_populate. Raises on the first failure.
    """
    espdeploy = _need_module("espdeploy")          # fail before any file is created
    rootfs = _need_module("rootfs_placeholder")
    floor = getattr(espdeploy, "MIN_ESP", None)
    if floor is not None and esp_mib * MIB < floor:
        raise MkimageError("ESP_TOO_SMALL", "esp_mib %d is below the %d MiB espdeploy can populate" % (esp_mib, floor // MIB))
    lay = create_image(path, size_bytes, esp_mib, root_mib, overwrite, disk_guid, guard)
    kw = {"initramfs": initramfs}
    if limine_dir:
        kw["limine_dir"] = limine_dir
    root = lay.part(NAME_ROOT).as_dict()
    run_steps(lay, [
        lambda pth, l: espdeploy.populate_esp(pth, l, kernel, limine_conf, **kw),
        lambda pth, l: espdeploy.bios_install(pth, l),
        lambda pth, l: rootfs.root_populate(pth, root),
    ], guard=guard)
    return lay


def _parse_size(s):
    m = re.fullmatch(r"(\d+)([KMGkmg]?)", s.strip())
    if not m:
        raise MkimageError("BAD_SIZE", "size %r is not like 2G, 512M, 1048576" % s)
    mult = {"": 1, "k": 1024, "m": MIB, "g": 1024 * MIB}[m.group(2).lower()]
    return int(m.group(1)) * mult


def main(argv=None):
    class _Parser(argparse.ArgumentParser):
        def error(self, message):      # same one-line refusal format, exit 2, nothing created
            print("mkimage: REFUSED USAGE: %s" % message, file=sys.stderr)
            raise SystemExit(2)

    ap = _Parser(prog="mkimage", description="Create an Axiovarn stage-1 disk image FILE (never a device).")
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("create", help="create a sparse image file with a GPT")
    c.add_argument("path")
    c.add_argument("--size", help="image size, e.g. 2G (default: just enough)")
    c.add_argument("--esp-mib", type=int, default=1024, help="ESP size in MiB (default 1024)")
    c.add_argument("--root-mib", type=int, default=64, help="rootfs placeholder size in MiB (default 64)")
    c.add_argument("--overwrite", action="store_true", help="replace an existing EMPTY or marker-stamped image file")
    c.add_argument("--disk-guid", help="fixed disk GUID (tests, reproducible images)")
    c.add_argument("--json", action="store_true", help="print the layout as JSON")
    b = sub.add_parser("build", help="create the image and fill ESP, BIOS boot and rootfs placeholder")
    for sp in (b,):
        sp.add_argument("path")
        sp.add_argument("--kernel", required=True, help="kernel ELF to put on the ESP")
        sp.add_argument("--limine-conf", required=True, help="limine.conf to put on the ESP")
        sp.add_argument("--initramfs")
        sp.add_argument("--limine-dir", help="directory with the Limine files (default /usr/share/limine)")
        sp.add_argument("--size")
        sp.add_argument("--esp-mib", type=int, default=1024)
        sp.add_argument("--root-mib", type=int, default=64)
        sp.add_argument("--overwrite", action="store_true")
        sp.add_argument("--disk-guid")
        sp.add_argument("--json", action="store_true")
    a = ap.parse_args(argv)
    try:
        import imgguard
        size = _parse_size(a.size) if a.size is not None else None
        if a.cmd == "build":
            lay = build_image(a.path, a.kernel, a.limine_conf, size, a.esp_mib, a.root_mib, a.overwrite,
                              a.disk_guid, a.initramfs, a.limine_dir, imgguard)
        else:
            lay = create_image(a.path, size, a.esp_mib, a.root_mib, a.overwrite, a.disk_guid, imgguard)
    except MkimageError as e:
        print("mkimage: REFUSED/FAILED %s" % e, file=sys.stderr)
        return 3 if e.code in ("MISSING_TOOL", "MISSING_MODULE") else 2
    except OSError as e:
        print("mkimage: FAILED OSError: %s" % e, file=sys.stderr)
        return 2
    except Exception as e:  # ImgGuardError carries .code
        code = getattr(e, "code", None)
        if code is None:     # EspError, ValueError from a population step: still no traceback
            print("mkimage: FAILED %s: %s" % (type(e).__name__, e), file=sys.stderr)
            return 2
        print("mkimage: REFUSED %s: %s" % (code, e), file=sys.stderr)
        return 2
    if a.json:
        print(lay.to_json())
    else:
        print("created %s (%d bytes, sparse)" % (lay.path, lay.size_bytes))
        for p in lay.partitions:
            print("  p%d %-9s %s start=%d size=%d" % (p.index, p.name, p.type_guid, p.start_byte, p.size_bytes))
    return 0


if __name__ == "__main__":
    sys.exit(main())
