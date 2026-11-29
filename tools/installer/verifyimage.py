#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""verifyimage.py: read-only verifier for stage-1 installer IMAGE FILES (T038, L09-W05).

Checks, in order: path safety (pinned open), GPT (reuses detect.py: both headers, both CRCs, agreement,
bounds, overlap, image size vs backup header), the ESP partition, the ESP files through
mtools (mdir/mtype with -i IMAGE@@OFFSET, which only read), and the rootfs placeholder marker.
Every check yields {id, ok, reason}; the verdict is PASS only if all checks pass.
A missing tool is a FAILED check, never a skip.

Safety: image FILES only. Paths under /dev, /sys, /proc, symlinks and non-regular files are
refused (detect.check_path). detect.ReadOnlyImage pins the image: O_PATH|O_NOFOLLOW open, fstat
S_ISREG, reopen read-only through /proc/self/fd/N; mtools get /proc/self/fd/N@@OFFSET with the fd
passed on (needs detect.py with .fd and .proc_path, W03 69489b47). mtools commands used are mdir and
mtype only. Nothing is mounted. No sudo.

Layout constants are DEFAULTS in LAYOUT and can be overridden with --layout FILE.json
(see docs/installer/15-stage1-layout.md when it lands).

Usage: verifyimage.py IMAGE [--layout FILE.json] [--no-rootfs] [--json]
Exit: 0 PASS, 1 FAIL, 2 usage error.
"""
import json, os, shutil, struct, subprocess, sys

sys.path.append(os.path.dirname(os.path.abspath(__file__)))   # last: a pre-merge overlay dir on sys.path wins
import detect  # noqa: E402

LIMINE_BIOS_BOOT = "21686148-6449-6E6F-744E-656564454649"
LAYOUT = {
    "sector_size": 512,
    "esp_index": 2,                      # 1-based GPT entry slot (p1 BIOSBOOT, p2 ESP, p3 ROOT)
    "esp_type_guid": detect.ESP,
    "esp_min_bytes": 34 << 20,          # mkimage and espdeploy floor (L09 ruling)
    "esp_files": {                       # path inside the ESP -> required leading bytes
        "EFI/BOOT/BOOTX64.EFI": "MZ",
        "boot/limine/limine.conf": "",
        "boot/kernel.elf": "\x7fELF",
        "boot/limine/limine-bios.sys": "",   # W02: BIOS side leaves it on the ESP
    },
    "esp_name": "ESP",
    "esp_fat_label": "AXESP",   # W02: stable (espdeploy ESP_LABEL); None to skip
    "image_marker": "AXIOVARN-IMAGE-V1\n",   # W04 imgguard marker, byte offset below
    "image_marker_offset": 0x10000,
    "bios_boot_index": 1,                # W01: always created in stage 1; None to skip
    "bios_boot_name": "BIOSBOOT",
    "bios_boot_type_guid": LIMINE_BIOS_BOOT,
    "rootfs_index": 3,
    "rootfs_type_guid": "7F25C547-6C7D-4307-8637-B347D81CE3BA",   # W03
    "rootfs_marker": "AXIOVARN-ROOTFS\0placeholder=1\nversion=1\nlabel=axiovarn-root\n",  # W03: 16-byte magic + text
    "rootfs_tail": "AXV-ROOTFS-END!!",   # last 16 bytes of the partition
    "rootfs_marker_offset": 0,
    "rootfs_name": "ROOT",
    "tool_timeout_s": 20,
}


class Report:
    def __init__(self):
        self.checks = []

    def add(self, cid, ok, reason):
        self.checks.append({"id": cid, "ok": bool(ok), "reason": reason})
        return bool(ok)

    @property
    def ok(self):
        return bool(self.checks) and all(c["ok"] for c in self.checks)

    def dump(self, image):
        return {"image": image, "verdict": "PASS" if self.ok else "FAIL", "checks": self.checks,
                "failed": [c["id"] for c in self.checks if not c["ok"]]}


def _run_mtools(tool, img, offset, arg, timeout, cap=4096):
    """Run mdir/mtype read-only. Returns (rc, first `cap` bytes of stdout, stderr text)."""
    exe = shutil.which(tool)
    if not exe:
        return None, b"", f"{tool} not found (install mtools)"
    env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "LC_ALL": "C", "MTOOLS_SKIP_CHECK": "0"}
    cmd = [exe, "-i", f"{img.proc_path}@@{offset}", f"::{arg}"]
    try:
        p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env,
                             pass_fds=(img.fd,))
    except OSError as e:
        return None, b"", f"{tool}: {e}"
    try:
        out = p.stdout.read(cap)
        p.stdout.close()          # stop big files early; mtype sees EPIPE
        if len(out) >= cap:
            p.terminate()
        err = p.stderr.read(2048).decode("utf-8", "replace").strip()
        try:
            rc = p.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait()
            return None, out, f"{tool} timed out"
        if len(out) >= cap:
            rc = 0
        return rc, out, err
    finally:
        if p.poll() is None:
            p.kill()
            p.wait()
        p.stderr.close()


def verify(path, layout=None, check_rootfs=True):
    L = dict(LAYOUT)
    L.update(layout or {})
    rep = Report()
    bad = [c for c in ("@@", ":", "\0") if c in str(path)]
    if bad:     # '@@' would let a path inject an mtools offset, ':' a drive spec
        rep.add("path", False, f"refusing path containing {bad!r}: mtools -i IMAGE@@OFFSET and drive specs must not be injectable")
        return rep, path
    try:
        img = detect.ReadOnlyImage(path)   # W03: lstat checks, O_PATH|O_NOFOLLOW, fstat S_ISREG, reopen via /proc/self/fd
    except (detect.DetectError, ValueError) as e:
        rep.add("path", False, str(e))
        return rep, path
    ap = img.path
    rep.add("path", True, "regular file, not under /dev, /sys, /proc, not a symlink; opened O_PATH, checked, reopened via /proc/self/fd")
    ss = L["sector_size"]
    with img:
        total = img.size // ss
        if L["image_marker"]:
            m = L["image_marker"].encode()
            got = img.read(L["image_marker_offset"], len(m))
            rep.add("image_marker", got == m, "image marker found" if got == m else
                    f"image marker not found at offset {L['image_marker_offset']:#x}")
        parts = _check_gpt(img, rep, L, total)
        if parts is None:
            return rep, ap
        esp = parts.get(L["esp_index"])
        if _check_esp_part(rep, L, esp, img.size, ss):
            _check_esp_files(rep, L, img, esp["start_lba"] * ss)
        if L["bios_boot_index"]:
            b = parts.get(L["bios_boot_index"])
            good = bool(b) and b["type_guid"] == L["bios_boot_type_guid"].upper() \
                and (not L["bios_boot_name"] or b["name"] == L["bios_boot_name"])
            rep.add("bios_boot_partition", good, "BIOS boot partition present with the expected type and label" if good
                    else f"slot {L['bios_boot_index']} missing, wrong type or wrong label")
        if L["bios_boot_index"] and parts.get(L["bios_boot_index"]) and L.get("bios_check", True) \
                and all(c["ok"] for c in rep.checks if c["id"].startswith("gpt_")):
            _check_bios_code(img, rep, L, parts[L["bios_boot_index"]], ss)
        if check_rootfs:
            _check_rootfs(img, rep, L, parts.get(L["rootfs_index"]), ss)
    return rep, ap


def _check_gpt(img, rep, L, total):
    ss = L["sector_size"]
    mbr = img.read(0, 512)
    if len(mbr) < 512 or mbr[510:512] != b"\x55\xaa":
        rep.add("pmbr", False, "protective MBR missing (no 0x55AA)")
    elif not any(mbr[446 + 16 * i + 4] == 0xEE for i in range(4)):
        rep.add("pmbr", False, "protective MBR has no 0xEE entry")
    else:
        rep.add("pmbr", True, "protective MBR present")
    h, why = detect.parse_gpt_header(img, 1, ss)
    if not h:
        rep.add("gpt_primary", False, f"primary GPT header unreadable: {why}")
        return None
    if not h["header_crc_ok"]:
        rep.add("gpt_primary_crc", False, "primary GPT header CRC mismatch")
    elif not h["array_crc_ok"]:
        rep.add("gpt_primary_crc", False, "primary GPT entry array CRC mismatch (or array truncated)")
    else:
        rep.add("gpt_primary_crc", True, "primary header and entry array CRC ok")
    if h["alt_lba"] != total - 1:
        rep.add("gpt_backup", False, f"backup header LBA {h['alt_lba']} but image has {total} sectors (truncated or grown image)")
    else:
        b, bw = detect.parse_gpt_header(img, h["alt_lba"], ss)
        if not b:
            rep.add("gpt_backup", False, f"backup GPT header unreadable: {bw}")
        elif not (b["header_crc_ok"] and b["array_crc_ok"]):
            rep.add("gpt_backup", False, "backup GPT CRC mismatch")
        elif b["disk_guid"] != h["disk_guid"] or b["arr_crc"] != h["arr_crc"]:
            rep.add("gpt_backup", False, "primary and backup GPT disagree")
        else:
            rep.add("gpt_backup", True, "backup header and array match the primary")
    ents = detect.gpt_entries(h)
    parts = {e["index"]: e for e in ents}
    bad = [e["index"] for e in ents if e["start_lba"] > e["end_lba"] or e["start_lba"] < h["first"] or e["end_lba"] > h["last"]]
    rep.add("gpt_bounds", not bad, "all partitions inside usable range" if not bad else f"partitions out of bounds or inverted: {bad}")
    srt = sorted(ents, key=lambda e: e["start_lba"])
    ov = [(a["index"], c["index"]) for a, c in zip(srt, srt[1:]) if c["start_lba"] <= a["end_lba"]]
    rep.add("gpt_overlap", not ov, "no overlapping partitions" if not ov else f"overlapping partitions: {ov}")
    return parts


def _check_esp_part(rep, L, esp, size, ss):
    if not esp:
        rep.add("esp_partition", False, f"no partition in slot {L['esp_index']}")
        return False
    if L["esp_name"] and esp["name"] != L["esp_name"]:
        rep.add("esp_partition", False, f"ESP label {esp['name']!r} is not {L['esp_name']!r}")
        return False
    if esp["type_guid"] != L["esp_type_guid"].upper():
        rep.add("esp_partition", False, f"slot {L['esp_index']} type {esp['type_guid']} is not the ESP type")
        return False
    end = (esp["end_lba"] + 1) * ss
    if end > size:
        rep.add("esp_partition", False, "ESP extends past the end of the image (truncated)")
        return False
    if end - esp["start_lba"] * ss < L["esp_min_bytes"]:
        rep.add("esp_partition", False, f"ESP is {(end - esp['start_lba'] * ss) >> 20} MiB, below the {L['esp_min_bytes'] >> 20} MiB floor")
        return False
    rep.add("esp_partition", True, f"ESP in slot {L['esp_index']}, LBA {esp['start_lba']}-{esp['end_lba']}")
    return True


def _check_esp_files(rep, L, img, offset):
    t = L["tool_timeout_s"]
    rc, out, err = _run_mtools("mdir", img, offset, "", t)
    if rc is None:
        rep.add("esp_fat", False, err)
        return
    if rc != 0:
        rep.add("esp_fat", False, f"cannot read the FAT filesystem in the ESP: {err or 'mdir failed'}")
        return
    rep.add("esp_fat", True, "FAT filesystem readable")
    if L["esp_fat_label"]:
        import re
        m = re.search(rb"Volume in drive :? ?(?:is (\S+)|has no label)", out)
        got = m.group(1).decode("latin-1") if m and m.group(1) else None
        rep.add("esp_fat_label", got == L["esp_fat_label"],
                f"FAT label {got!r}" if got == L["esp_fat_label"] else f"FAT label is {got!r}, expected {L['esp_fat_label']!r}")
    for name, magic in L["esp_files"].items():
        cid = "esp_file:" + name
        rc, out, err = _run_mtools("mtype", img, offset, name, t)
        want = magic.encode("latin-1")
        if rc is None:
            rep.add(cid, False, err)
        elif rc != 0:
            rep.add(cid, False, f"missing or unreadable: {err or 'mtype failed'}")
        elif not out:
            rep.add(cid, False, "file is empty")
        elif want and not out.startswith(want):
            rep.add(cid, False, f"unexpected leading bytes {out[:4]!r}, wanted {want!r}")
        else:
            rep.add(cid, True, "present, non-empty" + (f", starts with {want!r}" if want else ""))


def _check_bios_code(img, rep, L, b, ss):
    """Exact check against a reference that `limine bios-install` produces NOW.

    A scratch file (regular, under AXIOVARN_SCRATCH, removed afterwards) is made from the image's bytes
    up to the end of the BIOS boot partition, with MBR bytes 0..439 and the whole BIOS boot partition
    zeroed. `limine bios-install SCRATCH INDEX` is run on that file only, never on the image. The image
    must carry byte-for-byte what limine wrote: MBR boot code (0..439) and the BIOS boot partition. This
    depends on the installed limine binary (stage data is built into it); a different limine version than
    the one that built the image makes the check FAIL, which is the safe direction. The image is not
    modified. A missing limine binary FAILS the check. The reference needs a valid GPT, so it is only
    built when every gpt_* check passed (the verdict is already FAIL otherwise)."""
    import tempfile
    start = b["start_lba"] * ss
    end = (b["end_lba"] + 1) * ss
    if end > img.size or end - start > (64 << 20):
        rep.add("bios_mbr_code", False, "BIOS boot partition outside the image or implausibly large")
        rep.add("bios_stage2", False, "BIOS boot partition outside the image or implausibly large")
        return
    exe = shutil.which("limine")
    if not exe:
        for cid in ("bios_mbr_code", "bios_stage2"):
            rep.add(cid, False, "limine not found: cannot build the reference (install limine)")
        return
    head = bytearray(img.read(0, end))
    head[0:440] = bytes(440)
    head[start:end] = bytes(end - start)
    root = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
    os.makedirs(root, exist_ok=True)
    d = tempfile.mkdtemp(prefix="axv-verify-", dir=root)
    try:
        ref = os.path.join(d, "ref.img")
        with open(ref, "wb") as f:
            f.write(head)
            f.truncate(end + (1 << 20))     # limine refuses a partition that ends inside the alternate GPT
        env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "LC_ALL": "C"}
        try:
            r = subprocess.run([exe, "bios-install", ref, str(b["index"])], stdin=subprocess.DEVNULL,
                               capture_output=True, env=env, timeout=L["tool_timeout_s"])
            ok = r.returncode == 0
            why = (r.stderr or r.stdout).decode("utf-8", "replace").strip()[:200]
        except (OSError, subprocess.TimeoutExpired) as e:
            ok, why = False, str(e)
        if not ok:
            for cid in ("bios_mbr_code", "bios_stage2"):
                rep.add(cid, False, f"could not build the limine reference: {why}")
            return
        with open(ref, "rb") as f:
            want = f.read()
    finally:
        shutil.rmtree(d, ignore_errors=True)
    got_mbr, want_mbr = img.read(0, 440), want[:440]
    rep.add("bios_mbr_code", got_mbr == want_mbr,
            "MBR boot code equals what limine bios-install writes" if got_mbr == want_mbr else
            f"MBR boot code differs from the limine reference in {sum(x != y for x, y in zip(got_mbr, want_mbr))} of 440 bytes")
    got_p, want_p = img.read(start, end - start), want[start:end]
    rep.add("bios_stage2", got_p == want_p and any(want_p),
            "BIOS boot partition equals what limine bios-install writes" if got_p == want_p and any(want_p) else
            f"BIOS boot partition differs from the limine reference in {sum(x != y for x, y in zip(got_p, want_p))} bytes"
            if got_p != want_p else "limine reference is empty")


def _check_rootfs(img, rep, L, part, ss):
    if not part:
        rep.add("rootfs_partition", False, f"no partition in slot {L['rootfs_index']}")
        return
    if L["rootfs_type_guid"] and part["type_guid"] != L["rootfs_type_guid"].upper():
        rep.add("rootfs_partition", False, f"type {part['type_guid']} is not {L['rootfs_type_guid'].upper()}")
        return
    if L["rootfs_name"] and part["name"] != L["rootfs_name"]:
        rep.add("rootfs_partition", False, f"label {part['name']!r} is not {L['rootfs_name']!r}")
        return
    if (part["end_lba"] + 1) * ss > img.size:
        rep.add("rootfs_partition", False, "rootfs partition extends past the end of the image")
        return
    rep.add("rootfs_partition", True, f"slot {L['rootfs_index']} present")
    m = L["rootfs_marker"].encode()
    got = img.read(part["start_lba"] * ss + L["rootfs_marker_offset"], len(m))
    rep.add("rootfs_marker", got == m,
            "placeholder marker found" if got == m else f"placeholder marker not found (read {got[:16]!r})")
    if L["rootfs_tail"]:
        t = L["rootfs_tail"].encode()
        got = img.read((part["end_lba"] + 1) * ss - len(t), len(t))
        rep.add("rootfs_tail", got == t, "tail sentinel found" if got == t else f"tail sentinel missing (read {got!r})")


def main(argv):
    args, layout, js, rootfs, image = argv[1:], {}, False, True, None
    i = 0
    while i < len(args):
        a = args[i]
        if a == "--layout" and i + 1 < len(args):
            try:
                with open(args[i + 1]) as f:
                    layout = json.load(f)
            except (OSError, ValueError) as e:
                print(f"verifyimage: bad layout file: {e}", file=sys.stderr)
                return 2
            i += 1
        elif a == "--json":
            js = True
        elif a == "--no-rootfs":
            rootfs = False
        elif a.startswith("-") or image:
            print(__doc__.split("Usage:")[1].strip().splitlines()[0], file=sys.stderr)
            return 2
        else:
            image = a
        i += 1
    if not image:
        print("usage: verifyimage.py IMAGE [--layout FILE.json] [--no-rootfs] [--json]", file=sys.stderr)
        return 2
    rep, ap = verify(image, layout, rootfs)
    d = rep.dump(ap)
    if js:
        print(json.dumps(d, indent=2))
    else:
        for c in rep.checks:
            print(f"{'ok  ' if c['ok'] else 'FAIL'} {c['id']}: {c['reason']}")
        print(d["verdict"])
    return 0 if rep.ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
