#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""detect.py: read-only multiboot detection for FAKE disk image files (T015, L09-W03).

Safety: images are opened O_RDONLY only. Paths under /dev, /sys, /proc, symlinks
and non-regular files are refused in code. The reader class has no write method.
Nothing is mounted. Uncertain means UNKNOWN (untouchable). See docs/installer/03-multiboot.md.

Usage: detect.py IMAGE [--serial S] [--protected S1,S2] [--all-disks IMG ...]
Prints JSON. Serial defaults to the sidecar IMAGE-with-.json (mkfakedisk format).
"""
import hashlib, json, os, stat, struct, sys, uuid, zlib

MIB = 1 << 20
ESP = "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"
WIN_DATA = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"
MSR = "E3C9E316-0B5C-4DB8-817D-F92DF00215AE"
RECOVERY = "DE94BBA4-06D1-4D40-A16A-BFD50179D6AC"
LINUX = "0FC63DAF-8483-4772-8E79-3D69D8477DE4"
SWAP = "0657FD6D-A4AB-43C4-84E5-0933C84B4F4F"
ROOTFS_PH = "7F25C547-6C7D-4307-8637-B347D81CE3BA"   # Axiovarn rootfs placeholder (docs/installer/15)
LVM_T = "E6D6D379-F507-44C2-A23C-238F2A3DF928"
RAID_T = "A19D880F-05FC-4D3B-A006-743F0F84911E"
MAX_EBR = 128
HARD_LIST = {"WINDOWS_SYSTEM", "WINDOWS_MSR", "WINDOWS_RECOVERY", "BITLOCKER", "LUKS", "LVM_PV", "RAID_MEMBER", "UNKNOWN"}


class DetectError(Exception):
    pass


def check_path(path):
    ap = os.path.abspath(path)
    if ap == "/dev" or ap.startswith(("/dev/", "/sys/", "/proc/")) or ap in ("/sys", "/proc"):
        raise DetectError(f"refusing path under /dev, /sys or /proc: {path}")
    if os.path.islink(ap):
        raise DetectError(f"refusing symlink: {path}")
    if not os.path.exists(ap):
        raise DetectError(f"no such file: {path}")
    if not stat.S_ISREG(os.lstat(ap).st_mode):
        raise DetectError(f"refusing non-regular file: {path}")
    return ap


class ReadOnlyImage:
    """Only read access exists. No write, truncate or flush methods.

    Opening never touches an object that is not a regular file: check_path refuses by lstat first, then the name is
    opened O_PATH|O_NOFOLLOW (opens nothing), fstat must be a regular file with the lstat dev+inode, and only then is it
    reopened O_RDONLY through /proc/self/fd/N and fstat'ed again. A device, FIFO or swapped-in symlink is therefore never
    opened non-O_PATH. This narrows the name-swap window; it does not close it (the first step resolves the name)."""

    def __init__(self, path):
        self.path = check_path(path)
        st = os.lstat(self.path)
        pfd = os.open(self.path, getattr(os, "O_PATH", 0o10000000) | os.O_NOFOLLOW | os.O_CLOEXEC)
        try:
            pst = os.fstat(pfd)
            if not stat.S_ISREG(pst.st_mode) or (pst.st_dev, pst.st_ino) != (st.st_dev, st.st_ino):
                raise DetectError(f"image changed while being opened: {path}")
            self._fd = os.open("/proc/self/fd/%d" % pfd, os.O_RDONLY | os.O_CLOEXEC | os.O_NONBLOCK)
        finally:
            os.close(pfd)
        fst = os.fstat(self._fd)
        if not stat.S_ISREG(fst.st_mode) or (fst.st_dev, fst.st_ino) != (st.st_dev, st.st_ino):
            os.close(self._fd)
            raise DetectError(f"image changed while being opened: {path}")
        self.size = fst.st_size

    @property
    def fd(self):
        """The pinned read-only fd (for subprocess pass_fds)."""
        return self._fd

    @property
    def proc_path(self):
        """/proc/self/fd/N of the pinned fd: hand THIS to external read-only tools instead of the name."""
        return "/proc/self/fd/%d" % self._fd

    def read(self, off, n):
        if off < 0 or n < 0:
            raise DetectError("negative read")
        if off >= self.size:
            return b""
        return os.pread(self._fd, min(n, self.size - off), off)

    def close(self):
        os.close(self._fd)

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()


def guid_str(b):
    return str(uuid.UUID(bytes_le=bytes(b))).upper()


def crc(b):
    return zlib.crc32(b) & 0xFFFFFFFF


def parse_gpt_header(img, lba, ss):
    h = img.read(lba * ss, 92)
    if len(h) < 92 or h[:8] != b"EFI PART":
        return None, "no signature"
    hsize = struct.unpack_from("<I", h, 12)[0]
    if hsize < 92 or hsize > ss:
        return None, "bad header size"
    full = img.read(lba * ss, hsize)
    stored = struct.unpack_from("<I", full, 16)[0]
    ok_crc = crc(full[:16] + b"\0\0\0\0" + full[20:]) == stored
    d = dict(my_lba=struct.unpack_from("<Q", h, 24)[0], alt_lba=struct.unpack_from("<Q", h, 32)[0],
             first=struct.unpack_from("<Q", h, 40)[0], last=struct.unpack_from("<Q", h, 48)[0],
             disk_guid=guid_str(h[56:72]), ent_lba=struct.unpack_from("<Q", h, 72)[0],
             n=struct.unpack_from("<I", h, 80)[0], esz=struct.unpack_from("<I", h, 84)[0],
             arr_crc=struct.unpack_from("<I", h, 88)[0], header_crc_ok=ok_crc)
    if d["n"] > 4096 or d["esz"] < 128 or d["esz"] > 1024 or d["my_lba"] != lba:
        return None, "implausible header fields"
    arr = img.read(d["ent_lba"] * ss, d["n"] * d["esz"])
    d["array_crc_ok"] = len(arr) == d["n"] * d["esz"] and crc(arr) == d["arr_crc"]
    d["_arr"] = arr
    return d, None


def gpt_entries(h):
    out = []
    for i in range(h["n"]):
        e = h["_arr"][i * h["esz"]:(i + 1) * h["esz"]]
        if len(e) < 128 or e[:16] == b"\0" * 16:
            continue
        s, en = struct.unpack_from("<QQ", e, 32)
        name = e[56:128].decode("utf-16-le", "replace").split("\0")[0]
        out.append(dict(index=i + 1, type_guid=guid_str(e[:16]), guid=guid_str(e[16:32]),
                        start_lba=s, end_lba=en, name=name))
    return out


def parse_mbr(img, ss, base_lba=0):
    s = img.read(0, 512)
    if len(s) < 512 or s[510:512] != b"\x55\xaa":
        return None
    ents = []
    for i in range(4):
        e = s[446 + 16 * i:462 + 16 * i]
        t = e[4]
        st, ln = struct.unpack_from("<II", e, 8)
        ents.append(dict(slot=i + 1, type=t, boot=e[0] == 0x80, start_lba=st, size_lba=ln))
    return ents


def mbr_logicals(img, ss, ext_start):
    out, seen, cur, n = [], set(), ext_start, 0
    problems = []
    while cur:
        if cur in seen or n >= MAX_EBR:
            problems.append("extended partition chain loop or too long")
            break
        seen.add(cur)
        n += 1
        s = img.read(cur * ss, 512)
        if len(s) < 512 or s[510:512] != b"\x55\xaa":
            problems.append("bad EBR signature")
            break
        e1, e2 = s[446:462], s[462:478]
        st, ln = struct.unpack_from("<II", e1, 8)
        if e1[4]:
            out.append(dict(type=e1[4], start_lba=cur + st, size_lba=ln))
        nxt = struct.unpack_from("<I", e2, 8)[0]
        cur = ext_start + nxt if e2[4] in (0x05, 0x0F, 0x85) and nxt else 0
    return out, problems


def fs_signature(img, off, length, ss):
    """Identify a filesystem/container by signature, reading only a few bytes."""
    b0 = img.read(off, 8192)
    if b0[3:11] == b"NTFS    ":
        return "ntfs"
    if b0[3:11] == b"-FVE-FS-":
        return "bitlocker"
    if b0[:16] == b"AXIOVARN-ROOTFS\0":
        return "axiovarn_placeholder"
    if b0[:6] == b"LUKS\xba\xbe":
        return "luks"
    if b0[82:90] == b"FAT32   ":
        return "fat32"
    if len(b0) >= 1082 and struct.unpack_from("<H", b0, 1024 + 56)[0] == 0xEF53:
        return "ext4"
    if len(b0) >= 4096 and b0[4086:4096] in (b"SWAPSPACE2", b"SWAP-SPACE"):
        return "swap"
    if b0[0:4] == b"XFSB":
        return "xfs"
    if len(b0) >= 1024 and b"LVM2 001" in b0[512:1024]:
        return "lvm_pv"
    if b0[0:4] == b"hsqs":
        return "squashfs"
    b1 = img.read(off + 0x10000, 0x48)
    if b1[0x40:0x48] == b"_BHRfS_M":
        return "btrfs"
    return None


def classify(type_guid, fs):
    """Combine type and content. Conflict or no match => UNKNOWN (untouchable)."""
    t = type_guid
    if t == ESP:
        return "ESP" if fs == "fat32" else "UNKNOWN"
    if t == MSR:
        return "WINDOWS_MSR"
    if t == RECOVERY:
        return "WINDOWS_RECOVERY"
    if t == WIN_DATA:
        return {"ntfs": "WINDOWS_SYSTEM", "bitlocker": "BITLOCKER"}.get(fs, "UNKNOWN")
    if t == LINUX:
        return {"ext4": "LINUX_FS", "btrfs": "LINUX_FS", "xfs": "LINUX_FS",
                "luks": "LUKS", "lvm_pv": "LVM_PV"}.get(fs, "UNKNOWN")
    if t == SWAP:
        return "LINUX_SWAP" if fs == "swap" else "UNKNOWN"
    if t == ROOTFS_PH:
        return "AXIOVARN_OWN" if fs == "axiovarn_placeholder" else "UNKNOWN"
    if t == LVM_T:
        return "LVM_PV" if fs == "lvm_pv" else "UNKNOWN"
    if t == RAID_T:
        return "RAID_MEMBER"
    return "UNKNOWN"


MBR_TYPE_GUID = {0x07: WIN_DATA, 0x27: RECOVERY, 0x83: LINUX, 0x82: SWAP, 0xEF: ESP, 0x8E: LVM_T, 0xFD: RAID_T}


OWNER_BY_CLASS = {
    "ESP": "esp", "WINDOWS_SYSTEM": "foreign-windows", "WINDOWS_MSR": "foreign-windows",
    "WINDOWS_RECOVERY": "foreign-windows", "BITLOCKER": "foreign-windows",
    "LINUX_FS": "foreign-linux", "LINUX_SWAP": "foreign-linux", "LUKS": "foreign-linux",
    "LVM_PV": "foreign-linux", "RAID_MEMBER": "foreign-linux",
    # A previous Axiovarn partition is NOT "axiovarn": plan.py and apply_driver.py give the exact owner
    # string "axiovarn" to partitions created by the plan being applied (no override needed). Anything
    # else is foreign and needs the per-partition owner override (INV-13/24/37).
    "AXIOVARN_OWN": "axiovarn-previous",
}


def owner_for_class(cls):
    """Owner string for plan.py/apply_driver.py. Unknown classes map to "unknown" (foreign). Never "axiovarn"."""
    return OWNER_BY_CLASS.get(cls, "unknown")


def shrink_eligible(cls, protected=False):
    """0.x policy (L09 decision): foreign shrink is deferred. Always False."""
    return False


def table_digest(img, ss):
    h = hashlib.sha256()
    h.update(img.read(0, 34 * ss))
    tail = max(0, img.size - 33 * ss)
    h.update(img.read(tail, 33 * ss))
    return h.hexdigest()


def sidecar_info(path):
    p = os.path.splitext(path)[0] + ".json"
    if os.path.isfile(p) and not os.path.islink(p):
        try:
            with open(p) as f:
                d = json.load(f)
            return d.get("serial"), bool(d.get("protected"))
        except (OSError, ValueError):
            return None, False
    return None, False


def detect(path, serial=None, protected_serials=None):
    """protected_serials=None means the list was not supplied: fail closed (INV-57), no auto-partitioning."""
    with ReadOnlyImage(path) as img:
        sc_serial, _sc_prot = sidecar_info(img.path)
        serial = serial or sc_serial
        res = dict(image=img.path, serial=serial, size_bytes=img.size,
                   protected=bool(serial and serial.strip().casefold() in {x.strip().casefold() for x in (protected_serials or ())}),
                   protected_list_supplied=protected_serials is not None,
                   problems=[], partitions=[], free_ranges=None, auto_partition_allowed=False)
        ss, gh = 512, None
        why = {}
        for cand in (512, 4096):
            h, w = parse_gpt_header(img, 1, cand)
            if h:
                ss, gh = cand, h
                break
            why[cand] = w
        res["sector_size"] = ss
        res["table_digest"] = table_digest(img, ss)
        mbr = parse_mbr(img, ss)
        parts = []
        first_usable, last_usable = MIB // ss, img.size // ss - 1
        if gh:
            res["table"] = "gpt"
            res["disk_guid"] = gh["disk_guid"]
            first_usable, last_usable = gh["first"], gh["last"]
            bk, bw = parse_gpt_header(img, gh["alt_lba"], ss) if gh["alt_lba"] < img.size // ss else (None, "alt out of range")
            bad = []
            if not (gh["header_crc_ok"] and gh["array_crc_ok"]):
                bad.append("primary GPT CRC mismatch")
            if not bk:
                bad.append(f"backup GPT unreadable: {bw}")
            else:
                if not (bk["header_crc_ok"] and bk["array_crc_ok"]):
                    bad.append("backup GPT CRC mismatch")
                if bk["disk_guid"] != gh["disk_guid"] or bk["arr_crc"] != gh["arr_crc"]:
                    bad.append("primary and backup GPT disagree")
            if gh["alt_lba"] != img.size // ss - 1:
                bad.append("backup header not at end of disk")
            if mbr and any(e["type"] not in (0, 0xEE) for e in mbr):
                res["problems"].append("hybrid MBR (GPT plus real MBR entries): foreign/special, not editable")
                res["status"] = "HYBRID_MBR"
            if bad:
                res["problems"] += bad
                res["status"] = "DAMAGED_TABLE"
            parts = gpt_entries(gh)
        elif mbr and any(e["type"] for e in mbr):
            res["table"] = "mbr"
            for e in mbr:
                if not e["type"]:
                    continue
                if e["type"] in (0x05, 0x0F, 0x85):
                    lg, pr = mbr_logicals(img, ss, e["start_lba"])
                    res["problems"] += pr
                    for j, l in enumerate(lg):
                        parts.append(dict(index=5 + j, type_guid=MBR_TYPE_GUID.get(l["type"], "MBR-%02X" % l["type"]),
                                          start_lba=l["start_lba"], end_lba=l["start_lba"] + l["size_lba"] - 1, logical=True))
                    continue
                if e["type"] == 0xEE:
                    res["problems"].append("protective MBR without valid GPT")
                    res["status"] = "DAMAGED_TABLE"
                    continue
                parts.append(dict(index=e["slot"], type_guid=MBR_TYPE_GUID.get(e["type"], "MBR-%02X" % e["type"]),
                                  start_lba=e["start_lba"], end_lba=e["start_lba"] + e["size_lba"] - 1))
        else:
            res["table"] = "none"
            head, tail = img.read(0, MIB), img.read(max(0, img.size - MIB), MIB)
            sig = fs_signature(img, 0, img.size, ss)
            if sig or any(head) or any(tail):
                res["status"] = "WHOLE_DISK_CONTENT"
                res["content_signature"] = sig
            else:
                res["status"] = "EMPTY"
                res["free_ranges"] = [[first_usable, last_usable]]
                res["auto_partition_allowed"] = protected_serials is not None
            return res
        # classify
        for p in parts:
            ln = (p["end_lba"] - p["start_lba"] + 1) * ss
            fs = fs_signature(img, p["start_lba"] * ss, ln, ss) if 0 <= p["start_lba"] < img.size // ss else None
            p["fs"] = fs
            p["class"] = classify(p["type_guid"], fs)
            p["size_bytes"] = ln
            p["touchable"] = False          # no default permission to modify/delete (INV-24/26)
            # INV-24/INV-13: only a per-partition named, typed-confirmed owner override can ever change a foreign
            # partition, never on a protected device, never implied by a mode. Detection only reports eligibility.
            p["override_possible"] = not res["protected"]
            p["hard_list"] = p["class"] in HARD_LIST
            p["shrink_eligible"] = shrink_eligible(p["class"], res["protected"])
        res["partitions"] = parts
        # table consistency (INV-27)
        incons = []
        srt = sorted(parts, key=lambda p: p["start_lba"])
        for p in srt:
            if p["end_lba"] < p["start_lba"] or p["start_lba"] < first_usable or p["end_lba"] > last_usable:
                incons.append(f"partition {p['index']} out of range or inverted")
        for a, b in zip(srt, srt[1:]):
            if b["start_lba"] <= a["end_lba"]:
                incons.append(f"partitions {a['index']} and {b['index']} overlap")
        gs = [p["guid"] for p in parts if "guid" in p]
        if len(gs) != len(set(gs)):
            incons.append("duplicate partition GUID")
        if incons:
            res["problems"] += incons
            res.setdefault("status", "INCONSISTENT")
        res.setdefault("status", "OK")
        if res["status"] == "OK":
            cur, free = first_usable, []
            for p in srt:
                if p["start_lba"] - cur >= MIB // ss:
                    free.append([cur, p["start_lba"] - 1])
                cur = p["end_lba"] + 1
            if last_usable - cur + 1 >= MIB // ss:
                free.append([cur, last_usable])
            res["free_ranges"] = free
            res["auto_partition_allowed"] = not res["protected"] and protected_serials is not None
            if protected_serials is None:
                res["problems"].append("protected-serials list not supplied: failing closed (INV-57)")
        return res


def resolve(images, serial):
    """Pick exactly one image whose serial matches. Zero or several => refuse (MB-02)."""
    hits = [p for p in images if sidecar_info(p)[0] == serial]
    if len(hits) != 1:
        raise DetectError(f"serial {serial!r} matches {len(hits)} devices; refusing")
    return hits[0]


def main(argv):
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument("images", nargs="+")
    ap.add_argument("--serial")
    ap.add_argument("--protected", default=None, help="comma list of protected serials (may be empty string); omitting it fails closed")
    a = ap.parse_args(argv)
    a.protected_given = a.protected is not None
    prot = [s for s in (a.protected or "").split(",") if s]
    try:
        out = [detect(p, a.serial if len(a.images) == 1 else None, prot if a.protected_given else None) for p in a.images]
    except DetectError as e:
        print(f"detect: {e}", file=sys.stderr)
        return 2
    print(json.dumps(out if len(out) > 1 else out[0], indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
