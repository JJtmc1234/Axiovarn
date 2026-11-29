#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""ESP population and Limine BIOS install for Axiovarn disk IMAGE FILES (T038 stage 1).

How the image is handed to tools (TOCTOU): the image is opened ONCE with O_PATH (opens nothing), checked
(regular file, same dev/ino as lstat, writable fd reopened through /proc/self/fd, fstat again, ident compared
with the fd's dev/ino when given) and then mformat/mmd/mcopy/mdir get `/proc/self/fd/N@@OFFSET` and limine
gets `/proc/self/fd/N` with pass_fds, so the tools act on the inode that was checked, not on whatever the
name points to later. Measured to work with mtools 4.0.49 and Limine 12.9.4. Input files (kernel, conf, initramfs, Limine files) get the same treatment: O_PATH|O_NOFOLLOW, S_ISREG, reopened via
/proc/self/fd, and mcopy reads `/proc/self/fd/N` (tested), so a FIFO, device or symlink as an input is refused
without a read or a hang. The by-name recheck in _Image.recheck (name must still point at the fd's inode) is a
fail-closed side effect, not needed for safety of the write. Remaining windows, stated
plainly: the CONTENT of an input file may change while mcopy reads it (inputs, not disk targets); /proc must be mounted (otherwise the open fails and
nothing runs); a hardlink to the image is not detected here (imgguard handles that at creation).
Fail-closed: every write first requires the imgguard image marker (and the ident, when given), so these
functions never write into an arbitrary regular file. Image files only: no mount, no sudo, no loop devices, no block devices. Uses
mtools with `-i IMAGE@@OFFSET` and `limine bios-install` on the file.

ESP layout produced (FAT32, label AXESP):
    EFI/BOOT/BOOTX64.EFI          Limine UEFI loader
    boot/limine/limine.conf       Limine config (same place as scripts/mkiso.sh)
    boot/kernel.elf               kernel
    boot/limine/limine-bios.sys   Limine BIOS stage file (searched at /boot/limine)
    boot/initramfs.cpio.gz        only if an initramfs is given
Functions: populate_esp(path, layout, ...), bios_install(path, layout) (mkimage Layout API),
populate_esp_range(...), bios_install_index(...), list_esp(...), read_esp_file(...), gpt_partitions(...).
Limits: the ESP must be >= 34 MiB (MIN_ESP; hard FAT32 floor is 33 MiB = 66512 clusters, 32 MiB gives 64496 < 65525;
the planned default of 1 GiB is fine), 512-byte sectors only, BIOS boot partition (EF02) >= 64 KiB.
Byte offset 0x10000 (image marker) is never written. Partitions are found by NAME (ESP, BIOSBOOT), any order.
Scratch: only under $AXIOVARN_SCRATCH (default ~/.cache/axiovarn/scratch), never /tmp.
"""

import contextlib, hashlib, os, shutil, stat, struct, subprocess, sys, uuid

import imgguard  # hard dependency (W04): path resolution, image marker, ident re-check. No fallback.

LIMINE_DIR = "/usr/share/limine"
ESP_LABEL = "AXESP"
BIOS_BOOT_GUID = "21686148-6449-6E6F-744E-656564454649"
ESP_GUID = "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"
# FAT32 needs >= 65525 clusters (spec). Measured with mformat 4.0.49 -F: 32 MiB gives 64496 clusters (too few),
# 33 MiB gives 66512 (ok). Policy floor is 34 MiB = 33 MiB hard floor plus one MiB margin (L09 ruling).
MIN_ESP = 34 * 1024 * 1024
O_PATH = getattr(os, "O_PATH", 0o10000000)


class EspError(Exception):
    pass


def check_image(path, writable=True):
    """Accept only an existing regular, non-symlink image file outside /dev. Returns (resolved_path, size)."""
    raw = os.fspath(path)
    if "@@" in raw or raw.startswith(":") or "\0" in raw:
        raise EspError("refusing path with '@@', leading ':' or NUL (mtools image-spec injection)")
    try:
        ap = imgguard.resolve_output_path(raw)
    except imgguard.ImgGuardError as ex:
        raise EspError(f"refusing path: {ex}")
    if "@@" in ap or ap.startswith(":"):
        raise EspError("refusing resolved path with '@@' (mtools image-spec injection)")
    try:
        st = os.lstat(ap)
    except FileNotFoundError:
        raise EspError(f"image does not exist: {path}")
    if not stat.S_ISREG(st.st_mode):  # lstat: a symlink or device is not regular, nothing is opened
        raise EspError(f"refusing non-regular file or symlink: {path}")
    if writable and not os.access(ap, os.W_OK):
        raise EspError(f"image not writable: {path}")
    return ap, st.st_size


def _tool(name):
    p = shutil.which(name)
    if not p:
        raise EspError(f"required tool missing: {name}")  # fail loudly, never skip
    return p


class _Image:
    """A verified, opened image. `path` is /proc/self/fd/N: the inode that was checked."""

    def __init__(self, fd, ap, st, ident, writable):
        self.fd, self.ap, self.ident, self.writable = fd, ap, ident, writable
        self.dev_ino = (st.st_dev, st.st_ino)
        self.size = st.st_size
        self.path = "/proc/self/fd/%d" % fd

    def pread(self, n, off):
        return os.pread(self.fd, n, off)

    def recheck(self):
        """Before every tool call: the fd is still the checked inode and the NAME still points at it."""
        fst = os.fstat(self.fd)
        if not stat.S_ISREG(fst.st_mode) or (fst.st_dev, fst.st_ino) != self.dev_ino:
            raise EspError("image changed while open")
        if self.ident is not None:
            try:
                imgguard.check_still_same(self.ap, self.ident)
            except imgguard.ImgGuardError as ex:
                raise EspError(f"image changed since creation: {ex}")
        try:
            lst = os.lstat(self.ap)
        except OSError:
            raise EspError("image path vanished")
        if (lst.st_dev, lst.st_ino) != self.dev_ino or not stat.S_ISREG(lst.st_mode):
            raise EspError("image path no longer names the checked file")

    def run(self, cmd, both=False, timeout=120, extra_fds=()):
        """Run a tool whose arguments contain self.path; passes the fd to the child."""
        self.recheck()
        env = dict(os.environ, MTOOLS_SKIP_CHECK="1", LC_ALL="C")
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, env=env, timeout=timeout,
                               pass_fds=(self.fd, *extra_fds))
        except subprocess.TimeoutExpired:
            raise EspError(f"{os.path.basename(cmd[0])} timed out after {timeout} s")
        if r.returncode != 0:
            raise EspError(f"{os.path.basename(cmd[0])} failed rc={r.returncode}: {(r.stderr or r.stdout).strip()}")
        return (r.stdout + r.stderr) if both else r.stdout

    def run_bytes(self, cmd, timeout=60):
        self.recheck()
        env = dict(os.environ, MTOOLS_SKIP_CHECK="1", LC_ALL="C")
        try:
            r = subprocess.run(cmd, capture_output=True, env=env, timeout=timeout, pass_fds=(self.fd,))
        except subprocess.TimeoutExpired:
            raise EspError(f"{os.path.basename(cmd[0])} timed out after {timeout} s")
        if r.returncode != 0:
            raise EspError(f"{os.path.basename(cmd[0])} failed rc={r.returncode}: {r.stderr.decode(errors='replace').strip()}")
        return r.stdout


@contextlib.contextmanager
def _open_image(image, writable, ident=None, need_marker=False):
    """Open IMAGE for tool use without ever opening a non-regular object (O_PATH first, see module docstring)."""
    ap, _ = check_image(image, writable)
    try:
        st = os.lstat(ap)
        pfd = os.open(ap, O_PATH | os.O_NOFOLLOW | os.O_CLOEXEC)
    except OSError as ex:
        raise EspError(f"cannot check image: {ex.strerror}")
    fd = -1
    try:
        pst = os.fstat(pfd)
        if not stat.S_ISREG(pst.st_mode) or (pst.st_dev, pst.st_ino) != (st.st_dev, st.st_ino):
            raise EspError("image changed while being checked")
        try:
            fd = os.open("/proc/self/fd/%d" % pfd, (os.O_RDWR if writable else os.O_RDONLY) | os.O_CLOEXEC | os.O_NONBLOCK)
        except OSError as ex:
            raise EspError(f"cannot open image through /proc/self/fd: {ex.strerror}")
    finally:
        os.close(pfd)
    try:
        fst = os.fstat(fd)
        if not stat.S_ISREG(fst.st_mode) or (fst.st_dev, fst.st_ino) != (st.st_dev, st.st_ino):
            raise EspError("image changed while being checked")
        if ident is not None and tuple(ident) != (fst.st_dev, fst.st_ino):
            raise EspError("image is not the file mkimage created (ident mismatch)")
        im = _Image(fd, ap, fst, ident, writable)
        if need_marker and im.pread(len(imgguard.IMAGE_MARKER), imgguard.MARKER_OFFSET) != imgguard.IMAGE_MARKER:
            raise EspError("refusing to write: file does not carry the Axiovarn image marker")
        im.recheck()
        yield im
    finally:
        os.close(fd)


@contextlib.contextmanager
def _open_input(path, what):
    """Open an INPUT file (kernel, conf, initramfs, Limine file) without opening anything that is not a regular
    file: O_PATH|O_NOFOLLOW (opens nothing), fstat S_ISREG, then reopen read-only through /proc/self/fd.
    A FIFO, device, directory or symlink is refused without a read or a hang. Yields (fd, /proc/self/fd/N)."""
    raw = os.fspath(path)
    if "\0" in raw:
        raise EspError(f"{what}: NUL in path")
    ap = os.path.abspath(raw)
    try:
        pfd = os.open(ap, O_PATH | os.O_NOFOLLOW | os.O_CLOEXEC)
    except OSError as ex:
        raise EspError(f"{what}: cannot use {ap}: {ex.strerror} (symlinks are refused)")
    fd = -1
    try:
        pst = os.fstat(pfd)
        if not stat.S_ISREG(pst.st_mode):
            raise EspError(f"{what}: not a regular file: {ap}")
        try:
            fd = os.open("/proc/self/fd/%d" % pfd, os.O_RDONLY | os.O_CLOEXEC | os.O_NONBLOCK)
        except OSError as ex:
            raise EspError(f"{what}: cannot open through /proc/self/fd: {ex.strerror}")
    finally:
        os.close(pfd)
    try:
        fst = os.fstat(fd)
        if not stat.S_ISREG(fst.st_mode) or (fst.st_dev, fst.st_ino) != (pst.st_dev, pst.st_ino):
            raise EspError(f"{what}: changed while being checked: {ap}")
        yield fd, "/proc/self/fd/%d" % fd
    finally:
        os.close(fd)


def _gpt(im):
    """Primary GPT of an opened image: [{index,type_guid,start,size,name}] in bytes."""
    for ss in (512, 4096):
        h = im.pread(92, ss)
        if h[:8] == b"EFI PART":
            break
    else:
        raise EspError("no GPT found")
    entries_lba, n, esz = struct.unpack_from("<QII", h, 72)
    if n < 1 or n > 128 or esz != 128:
        raise EspError(f"unsupported GPT entry table (count {n}, entry size {esz}); max 128 x 128")
    if entries_lba < 2 or entries_lba * ss + n * esz > im.size:
        raise EspError("GPT entry table lies outside the image")
    raw = im.pread(n * esz, entries_lba * ss)
    out = []
    for i in range(n):
        e = raw[i * esz:(i + 1) * esz]
        if e[:16] == b"\x00" * 16:
            continue
        first, last = struct.unpack_from("<QQ", e, 32)
        out.append({"index": i + 1, "type_guid": str(uuid.UUID(bytes_le=e[:16])).upper(),
                    "start": first * ss, "size": (last - first + 1) * ss,
                    "name": e[56:128].decode("utf-16-le").rstrip("\x00")})
    return out


def gpt_partitions(image):
    """Read the primary GPT of an image file (read-only, O_PATH-verified open)."""
    with _open_image(image, False) as im:
        return _gpt(im)


def _spec(path, off):
    return f"{path}@@{int(off)}"


def populate_esp_range(image, esp_offset, esp_size, kernel, limine_conf, limine_dir=LIMINE_DIR,
                       initramfs=None, label=ESP_LABEL, ident=None):
    """Format the ESP at [esp_offset, esp_offset+esp_size) of IMAGE as FAT32 and copy boot files in.

    Overwrites only that byte range (mformat on a fresh volume). Returns the list of ESP paths written.
    """
    with _open_image(image, True, ident, need_marker=True) as im:
        if esp_offset < (1 << 20) or esp_offset % 512 or esp_size % 512 or esp_size < MIN_ESP:
            raise EspError(f"bad ESP range (offset {esp_offset}, size {esp_size}; size must be >= {MIN_ESP}, 512-aligned)")
        if esp_offset + esp_size > im.size:
            raise EspError("ESP range extends past end of image")
        if not any(q["type_guid"] == ESP_GUID and q["start"] == esp_offset and q["size"] == esp_size
                   for q in _gpt(im)):
            raise EspError("range is not exactly an EFI System partition entry of the image's GPT")
        efi = os.path.join(os.path.abspath(limine_dir), "BOOTX64.EFI")
        bios = os.path.join(os.path.abspath(limine_dir), "limine-bios.sys")
        mformat, mmd, mcopy = _tool("mformat"), _tool("mmd"), _tool("mcopy")
        sources = [(efi, "EFI/BOOT/BOOTX64.EFI", "Limine UEFI loader"),
                   (limine_conf, "boot/limine/limine.conf", "limine config"),
                   (kernel, "boot/kernel.elf", "kernel"),
                   (bios, "boot/limine/limine-bios.sys", "Limine BIOS file")]
        if initramfs:
            sources.append((initramfs, "boot/initramfs.cpio.gz", "initramfs"))
        with contextlib.ExitStack() as stack:
            opened = []
            for src, dst, what in sources:  # open and verify ALL inputs before the first write
                fd, fpath = stack.enter_context(_open_input(src, what))
                if what == "kernel" and os.pread(fd, 4, 0) != b"\x7fELF":
                    raise EspError("kernel is not an ELF file")
                opened.append((fd, fpath, dst))
            s = _spec(im.path, esp_offset)
            im.run([mformat, "-i", s, "-F", "-T", str(esp_size // 512), "-v", label, "::"])
            im.run([mmd, "-i", s, "::EFI", "::EFI/BOOT", "::boot", "::boot/limine"])
            written = []
            for fd, fpath, dst in opened:  # mcopy reads the verified fd, not the name
                im.run([mcopy, "-i", s, fpath, "::" + dst], extra_fds=(fd,))
                written.append(dst)
        return written


def bios_install_index(image, bios_part_index, ident=None):
    """Run `limine bios-install /proc/self/fd/N INDEX` on the image. INDEX must be an EF02 partition."""
    with _open_image(image, True, ident, need_marker=True) as im:
        parts = {p["index"]: p for p in _gpt(im)}
        p = parts.get(int(bios_part_index))
        if not p or p["type_guid"] != BIOS_BOOT_GUID:
            raise EspError(f"partition {bios_part_index} is not a BIOS boot partition (type EF02)")
        if p["size"] < 64 * 1024:
            raise EspError("BIOS boot partition too small (< 64 KiB)")
        before = [(q["index"], q["type_guid"], q["start"], q["size"]) for q in _gpt(im)]
        out = im.run([_tool("limine"), "bios-install", im.path, str(int(bios_part_index))], both=True)
        after = [(q["index"], q["type_guid"], q["start"], q["size"]) for q in _gpt(im)]
        if before != after:
            raise EspError("partition table changed during bios-install")
        return out


def _part(layout, name):
    """Find a partition by NAME in a mkimage Layout (object or dict). Returns dict with start_byte,size_bytes,index."""
    parts = layout["partitions"] if isinstance(layout, dict) else layout.partitions
    for p in parts:
        g = (lambda k: p[k]) if isinstance(p, dict) else (lambda k: getattr(p, k))
        if g("name") == name:
            return {"index": g("index"), "start_byte": g("start_byte"), "size_bytes": g("size_bytes")}
    raise EspError(f"layout has no partition named {name}")


def _ident(layout):
    return layout.get("ident") if isinstance(layout, dict) else getattr(layout, "ident", None)


def populate_esp(image, layout, kernel, limine_conf, limine_dir=LIMINE_DIR, initramfs=None, label=ESP_LABEL):
    """mkimage entry point: format and fill the partition named ESP of LAYOUT. Returns ESP paths written."""
    e = _part(layout, "ESP")
    return populate_esp_range(image, e["start_byte"], e["size_bytes"], kernel, limine_conf, limine_dir,
                              initramfs, label, ident=_ident(layout))


def bios_install(image, layout):
    """mkimage entry point: limine bios-install using the partition named BIOSBOOT. Returns limine's output."""
    b = _part(layout, "BIOSBOOT")
    return bios_install_index(image, b["index"], ident=_ident(layout))


def list_esp(image, esp_offset):
    """Return sorted ESP file paths (mdir -/)."""
    with _open_image(image, False) as im:
        out = im.run([_tool("mdir"), "-i", _spec(im.path, esp_offset), "-b", "-/", "::"])
    return sorted(l.strip().lstrip(":").lstrip("/") for l in out.splitlines()
                  if l.strip() and not l.strip().endswith("/") and "." in os.path.basename(l))


def read_esp_file(image, esp_offset, path):
    with _open_image(image, False) as im:
        return im.run_bytes([_tool("mcopy"), "-i", _spec(im.path, esp_offset), "::" + path, "-"])


def sha256(b):
    return hashlib.sha256(b).hexdigest()


def _fresh_ident(path):
    """CLI: identity of the file as it is now (lstat, after the path checks); later opens must match it."""
    ap, _ = check_image(path, writable=True)
    st = os.lstat(ap)
    return (st.st_dev, st.st_ino)


if __name__ == "__main__":
    import argparse
    a = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    a.add_argument("image")
    a.add_argument("--esp-index", type=int, required=True, help="GPT index of the ESP partition")
    a.add_argument("--bios-index", type=int, help="GPT index of the BIOS boot (EF02) partition")
    a.add_argument("--kernel", required=True)
    a.add_argument("--conf", required=True)
    a.add_argument("--initramfs")
    a.add_argument("--limine-dir", default=LIMINE_DIR)
    a = a.parse_args()
    try:
        ident = _fresh_ident(a.image)  # every later open must be this same file
        parts = {p["index"]: p for p in gpt_partitions(a.image)}
        e = parts.get(a.esp_index)
        if not e or e["type_guid"] != ESP_GUID:
            raise EspError(f"partition {a.esp_index} is not an EFI System partition")
        for f in populate_esp_range(a.image, e["start"], e["size"], a.kernel, a.conf, a.limine_dir, a.initramfs,
                                    ident=ident):
            print("esp:", f)
        if a.bios_index:
            bios_install_index(a.image, a.bios_index, ident=ident)
            print("bios: limine stage installed to partition", a.bios_index)
    except EspError as ex:
        print(f"espdeploy: error: {ex}", file=sys.stderr)
        sys.exit(2)
