#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Axiovarn installer plan and dry-run engine (prototype, T015 / L09-W05).

Pure data in, pure data out. This module NEVER opens a block device. Disk
state comes from a JSON snapshot (e.g. produced from a fake disk image by the
mkfakedisk tooling); paths under /dev are refused outright.

Commands:
  plan.py dryrun PLAN.json [--json] [--protected-serials FILE]   validate, show before/after diff, print plan hash
  plan.py hash   PLAN.json              print the plan hash
  plan.py check  PLAN.json HASH --protected-serials FILE   exit 0 only if PLAN.json hashes to HASH
  plan.py ranges PLAN.json [--protected-serials FILE]   byte-range allow-list derived from the plan (for the write guard)
  plan.py selftest                      host-only self test
"""
import copy, hashlib, json, os, sys

SCHEMA = "axiovarn.installer.plan/1"
DESTRUCTIVE = {"delete", "format", "wipe-table"}
# "resize" is deliberately absent: resizing a foreign partition is design-only (INV-25).
OPS = {"create", "delete", "format", "wipe-table", "esp-write", "restore-table"}


class PlanError(Exception):
    pass


# ---------- canonical form and hash ----------
def canonical(obj):
    """Deterministic bytes: sorted keys, no whitespace, UTF-8, integers only (floats rejected)."""
    def chk(o):
        if isinstance(o, float):
            raise PlanError("floats are not allowed in a plan (use integer bytes)")
        if isinstance(o, dict):
            for k, v in o.items():
                if not isinstance(k, str):
                    raise PlanError("non-string key")
                chk(v)
        elif isinstance(o, list):
            for v in o:
                chk(v)
    chk(obj)
    return json.dumps(obj, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode()


def plan_hash(plan):
    """sha256 over the whole plan except the 'approval' block. The hash covers the
    before-state snapshot, so a plan made for one disk state cannot apply to another."""
    body = {k: v for k, v in plan.items() if k != "approval"}
    if isinstance(body.get("operations"), list):   # display-only field: not part of what is approved
        ops = copy.deepcopy(body["operations"])
        for o in ops:
            if isinstance(o, dict) and o.get("op") == "restore-table" and isinstance(o.get("backup"), dict):
                o["backup"].pop("dir_label", None)
        body["operations"] = ops
    return "sha256:" + hashlib.sha256(canonical(body)).hexdigest()


# ---------- loading and refusing real devices ----------
def load_plan(path):
    rp = os.path.realpath(path)
    if rp.startswith("/dev/") or path.startswith("/dev/"):
        raise PlanError("refusing to read from /dev: plans are files, never devices")
    with open(path, "rb") as f:
        return json.loads(f.read().decode())


def _need(d, key, typ, where):
    if key not in d or not isinstance(d[key], typ) or isinstance(d[key], bool) and typ is int:
        raise PlanError(f"{where}: missing or bad '{key}'")
    return d[key]


SECRET_WORDS = ("pass", "secret", "key_material", "keyfile", "password", "pin", "token", "private")
STACK_TYPES = {"raid", "luks", "lvm"}


import re
BYID_DIR = "/dev/disk/by-id/"
BYID_NAME = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._:+-]*$")
KERNEL_NAME = re.compile(r"^(nvme\d+(n\d+(p\d+)?)?|sd[a-z]+\d*|vd[a-z]+\d*|xvd[a-z]+\d*|hd[a-z]+\d*|mmcblk\d+(p\d+)?|loop\d+|sr\d+|dm-\d+|md\d+)$")
BYID_PREFIXES = ("nvme-", "ata-", "scsi-", "usb-", "wwn-", "virtio-", "mmc-", "FAKE-")
NO_SERIAL_IN_NAME = ("wwn-", "nvme-eui.", "nvme-uuid.")  # these by-id forms do not embed the serial


def _check_by_id(by_id, serial):
    """INV-02/05: device must be a real /dev/disk/by-id/<name> entry that is not a kernel name,
    contains no traversal, is a whole-disk entry, and (where the form embeds one) matches the serial."""
    if not serial:
        raise PlanError("device.serial must not be empty")
    if not by_id.startswith(BYID_DIR):
        raise PlanError("device.by_id must be /dev/disk/by-id/<name>; kernel names like nvme0n1 or sdb are refused")
    name = by_id[len(BYID_DIR):]
    if not BYID_NAME.match(name) or ".." in name:
        raise PlanError("device.by_id has a bad name (no slashes, traversal or odd characters)")
    if KERNEL_NAME.match(name) or not name.startswith(BYID_PREFIXES):
        raise PlanError("device.by_id is not a real by-id entry (kernel names and unknown prefixes are refused)")
    if re.search(r"-part\d+$", name):
        raise PlanError("device.by_id names a partition, not a whole disk")
    if not name.startswith(NO_SERIAL_IN_NAME) and serial not in name:
        raise PlanError("device.by_id does not contain the device serial")


GPT_ENTRIES_BYTES = 128 * 128  # 128 entries of 128 bytes


def _gpt_usable(size, sec):
    ent = -(-GPT_ENTRIES_BYTES // sec) * sec
    return 2 * sec + ent, size - sec - ent


HEX64 = re.compile(r"^[0-9a-f]{64}$")
RESTORE_REGIONS = ("pmbr", "primary_hdr", "primary_array", "backup_array", "backup_hdr")


def _restore_zone(name, size, sec):
    """Fixed byte zone each GPT metadata region must lie in (same layout as W12's ptbackup)."""
    ent = -(-GPT_ENTRIES_BYTES // sec) * sec
    return {"pmbr": (0, sec), "primary_hdr": (sec, 2 * sec), "primary_array": (2 * sec, 2 * sec + ent),
            "backup_array": (size - sec - ent, size - sec), "backup_hdr": (size - sec, size)}[name]


RESTORE_LABELS = {"pmbr": "protective MBR", "primary_hdr": "primary GPT header", "primary_array": "primary GPT entries",
                  "backup_array": "backup GPT entries", "backup_hdr": "backup GPT header"}


def _check_restore(op, w, dev, size, sec):
    """restore-table (W12 recovery, T015): rewrite the partition table from a backup.
    Shape: {"op":"restore-table","backup":{"manifest_digest":<64 hex>,"disk_id":<serial>,"dir_label":<display only>},
            "regions":[{"name","off","len","sha256"}...]} (device/sector_size inside the op are optional and must match).
    Bound into the plan hash: manifest digest, disk_id and each region's offset, length and sha256
    (dir_label is display only and excluded). Writes are limited to the five GPT metadata
    regions (all required, each exactly its zone); nothing else may be in the plan. The engine cannot read the manifest: the caller
    copies its regions here and apply must re-verify the manifest digest (W12 ptbackup)."""
    b = _need(op, "backup", dict, w)
    if not HEX64.match(_need(b, "manifest_digest", str, f"{w}.backup")):
        raise PlanError(f"{w}: backup.manifest_digest must be 64 lowercase hex characters (sha256 of the backup manifest)")
    if _need(b, "disk_id", str, f"{w}.backup") != dev["serial"]:
        raise PlanError(f"{w}: backup.disk_id does not equal the device serial; restore to another disk is refused (INV-54)")
    if "dir_label" in b and not isinstance(b["dir_label"], str):
        raise PlanError(f"{w}: backup.dir_label must be a string")
    if "sector_size" in op and op["sector_size"] != sec:
        raise PlanError(f"{w}: sector_size does not match the device")
    if "device" in op and (op["device"].get("serial") != dev["serial"] or op["device"].get("by_id") != dev["by_id"]):
        raise PlanError(f"{w}: op.device does not match the plan device")
    regs = _need(op, "regions", list, w)
    seen = set()
    for j, r in enumerate(regs):
        ww = f"{w}.regions[{j}]"
        name = r.get("name")
        if name not in RESTORE_REGIONS or name in seen:
            raise PlanError(f"{ww}: name must be one of {list(RESTORE_REGIONS)}, each at most once")
        seen.add(name)
        off, ln = _need(r, "off", int, ww), _need(r, "len", int, ww)
        if not HEX64.match(_need(r, "sha256", str, ww)):
            raise PlanError(f"{ww}: sha256 must be 64 lowercase hex characters")
        zs, ze = _restore_zone(name, size, sec)
        if off != zs or off + ln != ze:   # exact zone, as W12's restore requires; a partial region could leave a bad array CRC
            raise PlanError(f"{ww}: region {name} must be exactly its GPT metadata zone [{zs},{ze}); partial regions and anything touching partition contents are refused")
    if seen != set(RESTORE_REGIONS):
        raise PlanError(f"{w}: restore-table needs all five regions {list(RESTORE_REGIONS)}; a partial restore would leave the table inconsistent")


def _check_stack(st, w):
    """Stack description: {type, members:[identity strings], extent_size, params:{...}}.
    Encryption params are descriptive only (type, cipher, kdf, keyslots); anything that looks
    like a secret is refused so a plan (and its hash and log) never carries one."""
    if not isinstance(st, dict) or st.get("type") not in STACK_TYPES:
        raise PlanError(f"{w}: stack.type must be one of {sorted(STACK_TYPES)}")
    mem = st.get("members", [])
    if not isinstance(mem, list) or not all(isinstance(m, str) and m for m in mem):
        raise PlanError(f"{w}: stack.members must be identity strings (serial or partition id)")
    if "extent_size" in st and (not isinstance(st["extent_size"], int) or st["extent_size"] <= 0):
        raise PlanError(f"{w}: stack.extent_size must be a positive integer (bytes)")
    def scan(o, path):
        if isinstance(o, dict):
            for k, v in o.items():
                if any(x in k.lower() for x in SECRET_WORDS) and k.lower() != "keyslots":
                    raise PlanError(f"{w}: {path}.{k} looks like a secret; plans never carry secrets")
                scan(v, f"{path}.{k}")
    scan(st.get("params", {}), "stack.params")


# ---------- validation and apply-to-model ----------
class _NoProtected:
    """The ONLY in-memory way to say "no device is protected" (same meaning as the '!none' line
    in the list file and W08's explicit none path). An empty collection, '' or None never means
    that. Same class name and meaning as W04's authparse.NO_PROTECTED."""
    def __repr__(self):
        return "NO_PROTECTED"


NO_PROTECTED = _NoProtected()


def normalize_protected(protected_serials):
    """None stays None (no list supplied: dry run warns, apply refuses). NO_PROTECTED (ours or
    W04's, recognised by class name) becomes an empty frozenset. Otherwise a list/tuple/set/
    frozenset of 1..64 serials; an EMPTY collection is refused (a failed read could produce one),
    as are str/bytes (substring risk), non-str or blank elements, whitespace padding, newlines,
    serials of 96+ chars and serials starting with '#' or '!'. Matching is always exact."""
    if protected_serials is None:
        return None
    if protected_serials is NO_PROTECTED or type(protected_serials).__name__ == "_NoProtected":
        return frozenset()
    if isinstance(protected_serials, (str, bytes)) or not isinstance(protected_serials, (set, frozenset, list, tuple)):
        raise PlanError("protected_serials must be a collection of serials or NO_PROTECTED, not a string or other type")
    if not protected_serials or len(protected_serials) > 64:
        raise PlanError("protected_serials is empty or too long; use NO_PROTECTED for an intentionally empty list")
    for x in protected_serials:
        if not isinstance(x, str) or not x or x != x.strip() or len(x) >= 96 or "\n" in x or x.startswith(("#", "!")):
            raise PlanError("protected_serials contains an invalid serial")
    return frozenset(protected_serials)


def validate_and_apply(plan, protected_serials=None):
    """Return (after_partitions, findings). Raises PlanError on invalid plans.
    Works on a model only; nothing here touches storage.
    protected_serials: the AUTHORITATIVE protected list (W03/W04), re-read from device metadata
    by the caller at apply time. device.protected in the plan is advisory only. None means the
    caller supplied no list; that is reported as a WARN finding and only the advisory flag applies."""
    if plan.get("schema") != SCHEMA:
        raise PlanError(f"schema must be {SCHEMA}")
    dev = _need(plan, "device", dict, "plan")
    for k in ("serial", "by_id"):
        _need(dev, k, str, "device")
    _check_by_id(dev["by_id"], dev["serial"])
    if dev.get("protected") is True:
        protected = True
    elif dev.get("protected", False) is False:
        protected = False
    else:
        raise PlanError("device.protected must be a boolean")
    protected_serials = normalize_protected(protected_serials)
    if protected_serials is not None and dev["serial"] in protected_serials:
        if protected is not True:
            raise PlanError("device serial is on the protected list but the plan says protected:false; refused (INV-03)")
    effective_protected = protected or (protected_serials is not None and dev["serial"] in protected_serials)
    size = _need(dev, "size_bytes", int, "device")
    # logical_sector is canonical; sector_size is accepted as an alias for older plans
    sec = dev.get("logical_sector", dev.get("sector_size"))
    if not isinstance(sec, int) or isinstance(sec, bool) or sec not in (512, 4096):
        raise PlanError("device.logical_sector (or sector_size) must be 512 or 4096")
    phys = dev.get("physical_sector", sec)
    align = dev.get("alignment", 1 << 20)
    for nm, v in (("physical_sector", phys), ("alignment", align)):
        if not isinstance(v, int) or isinstance(v, bool) or v <= 0:
            raise PlanError(f"device.{nm} must be a positive integer (bytes)")
    if phys < sec or phys % sec or align % phys:
        raise PlanError("need physical_sector a multiple of logical_sector and alignment a multiple of physical_sector")
    _need(plan, "authorized_device_serial", str, "plan")
    if plan["authorized_device_serial"] != dev["serial"]:
        raise PlanError("authorized_device_serial does not match device.serial")
    det = plan.get("deterministic")
    if det is not None:  # fixed values so test runs are reproducible; part of the hash
        if not isinstance(det, dict) or not isinstance(det.get("disk_guid"), str) or not isinstance(det.get("timestamp"), int):
            raise PlanError("deterministic needs disk_guid (string) and timestamp (integer seconds)")
    before = _need(plan, "before", list, "plan")
    ops = _need(plan, "operations", list, "plan")
    parts = {}
    for p in before:
        pid = _need(p, "id", str, "before")
        s, n = _need(p, "start", int, pid), _need(p, "size", int, pid)
        _need(p, "owner", str, pid)  # e.g. "foreign-windows", "foreign-linux", "esp", "unknown"
        if pid in parts:
            raise PlanError(f"duplicate partition id {pid}")
        parts[pid] = dict(p)
    findings, created = [], set()
    if protected_serials is None:
        findings.append(("WARN", "no authoritative protected list supplied; only the advisory device.protected flag was checked"))
    if effective_protected and ops:
        raise PlanError("protected device: no operation is allowed on it, in any mode (INV-03)")
    after = copy.deepcopy(parts)
    for i, op in enumerate(ops):
        w = f"operations[{i}]"
        kind = op.get("op")
        if kind not in OPS:
            raise PlanError(f"{w}: unknown op {kind!r}")
        tgt = op.get("target")
        if kind == "create":
            pid = _need(op, "id", str, w)
            if pid in after:
                raise PlanError(f"{w}: id {pid} already exists")
            after[pid] = {"id": pid, "start": _need(op, "start", int, w), "size": _need(op, "size", int, w),
                          "owner": "axiovarn", "label": op.get("label", "")}
            created.add(pid)
            if "stack" in op:
                _check_stack(op["stack"], w)
                after[pid]["stack"] = op["stack"]
            end = after[pid]["start"] + after[pid]["size"]
            for j, r in enumerate(op.get("metadata_ranges", [])):
                rs, re_ = _need(r, "start", int, f"{w}.metadata_ranges[{j}]"), _need(r, "end", int, f"{w}.metadata_ranges[{j}]")
                _need(r, "why", str, f"{w}.metadata_ranges[{j}]")
                if not (after[pid]["start"] <= rs < re_ <= end):
                    raise PlanError(f"{w}: metadata range {j} lies outside the partition it belongs to")
        elif kind == "restore-table":
            if len(ops) != 1:
                raise PlanError(f"{w}: restore-table must be the only operation in its plan")
            _check_restore(op, w, dev, size, sec)
            findings.append(("RESTORES", f"{w}: partition table replaced from backup manifest {op['backup']['manifest_digest']}; resulting partitions are defined by the backup and are not modelled here"))
        elif kind == "wipe-table":
            after = {}
            if op.get("confirm_wipe_serial") != dev["serial"]:
                raise PlanError(f"{w}: wipe-table needs confirm_wipe_serial equal to the device serial (INV-06/07)")
            foreign = sorted(p["id"] for p in parts.values() if p["owner"] != "axiovarn")
            if foreign:
                raise PlanError(f"{w}: wipe-table is refused: partitions not created by Axiovarn exist ({', '.join(foreign)}); delete them one by one with confirmation instead")
            after = {}
            created.clear()
            findings.append(("DESTROYS", f"{w}: wipe-table erases the whole partition table"))
        else:
            if tgt not in after:
                raise PlanError(f"{w}: target {tgt!r} not in plan model")
            t = after[tgt]
            if kind == "format":
                if tgt not in created:
                    raise PlanError(f"{w}: format/reformat of the pre-existing partition {tgt} ({t['owner']}) is refused; only partitions created by this plan are formattable (INV-32)")
                _need(op, "fs", str, w)
                t["fs"] = op["fs"]
            elif kind == "delete":
                if t["owner"] != "axiovarn" and not op.get("confirm_destroy_owner") == t["owner"]:
                    raise PlanError(f"{w}: deleting {tgt} ({t['owner']}) needs confirm_destroy_owner={t['owner']!r}")
                if t["owner"] != "axiovarn":
                    findings.append(("OVERRIDE", f"{w}: owner override (INV-13/24): delete foreign partition {tgt}, owner {t['owner']}, {t['size']} bytes"))
                findings.append(("DESTROYS", f"{w}: delete {tgt} ({t['owner']}, {t['size']} bytes)"))
                del after[tgt]
            elif kind == "esp-write":
                if t["owner"] != "esp":
                    raise PlanError(f"{w}: esp-write target must be an ESP partition")
                for k2, f in enumerate(_need(op, "files", list, w)):
                    fp = _need(f, "path", str, f"{w}.files[{k2}]")
                    if not fp.startswith("EFI/axiovarn/") or ".." in fp.split("/"):
                        raise PlanError(f"{w}: ESP files may only be written under EFI/axiovarn/ (INV-29): {fp}")
                    fs_, fe = _need(f, "start", int, w), _need(f, "end", int, w)
                    if not (t["start"] <= fs_ < fe <= t["start"] + t["size"]):
                        raise PlanError(f"{w}: file range outside the ESP")
    # geometry checks on the final layout
    lo, hi = _gpt_usable(size, sec)
    iv = sorted((p["start"], p["start"] + p["size"], p["id"]) for p in after.values())
    for s, e, pid in iv:
        if s < 0 or e <= s:
            raise PlanError(f"{pid}: empty or negative extent")
        if s % sec or e % sec:
            raise PlanError(f"{pid}: not sector aligned")
        if s < lo or e > hi:
            raise PlanError(f"{pid}: outside usable area [{lo},{hi})")
        if pid in created and s % align:
            findings.append(("WARN", f"{pid}: start not aligned to {align} bytes"))
    for a, b in zip(iv, iv[1:]):
        if a[1] > b[0]:
            raise PlanError(f"overlap between {a[2]} and {b[2]}")
    # foreign partitions must be byte-identical unless explicitly targeted
    touched = {op.get("target") for op in ops if op.get("target")}
    for pid, p in parts.items():
        if p["owner"] != "axiovarn" and pid not in touched and after.get(pid) != p and "wipe-table" not in {o["op"] for o in ops}:
            raise PlanError(f"internal: untargeted foreign partition {pid} changed")
    return after, findings


def diff(plan, after):
    before = {p["id"]: p for p in plan["before"]}
    rows = []
    for pid in sorted(set(before) | set(after), key=lambda k: (before.get(k) or after.get(k))["start"]):
        b, a = before.get(pid), after.get(pid)
        if b is None:
            rows.append(("+", pid, a))
        elif a is None:
            rows.append(("-", pid, b))
        elif a != b:
            rows.append(("~", pid, b, a))
        else:
            rows.append((" ", pid, b))
    return rows


def coalesce_labeled(ranges):
    """Merge identical and OVERLAPPING (start, end, label) ranges into sorted,
    non-overlapping (start, end, [labels]) entries. Merely ADJACENT ranges stay separate: a write
    straddling two adjacent allowed ranges must still be denied by the guard (INV-20).
    Labels are kept as a list."""
    out = []
    for st, en, why in sorted(ranges):
        if out and st < out[-1][1]:
            ps, pe, pl = out[-1]
            out[-1] = (ps, max(pe, en), pl if why in pl else pl + [why])
        else:
            out.append((st, en, [why]))
    return out


def write_ranges(plan, protected_serials=None):
    """Sorted, NON-OVERLAPPING (start, end, why) byte ranges apply may write; this is
    what the write guard (W08 wg_allow, which rejects overlaps) is fed. `why` is the labels
    joined with '; ' for display only: use write_range_labels() for the list, and never pass
    labels to the guard as authority."""
    return [(s, e, "; ".join(l)) for s, e, l in coalesce_labeled(_raw_ranges(plan, protected_serials))]


def write_range_labels(plan, protected_serials=None):
    return coalesce_labeled(_raw_ranges(plan, protected_serials))


coalesced_ranges = write_ranges  # older name, same behaviour


def before_digest(plan):
    """Digest of the before-state partition list (INV-17/18); also covered by plan_hash."""
    return "sha256:" + hashlib.sha256(canonical(plan["before"])).hexdigest()


def _raw_ranges(plan, protected_serials=None):
    """Byte ranges the apply step may write; everything else is denied by the write guard.
    Table structures (protective MBR, primary and backup GPT) are always included for
    any plan that changes the table."""
    sec, size = plan["device"].get("logical_sector", plan["device"].get("sector_size")), plan["device"]["size_bytes"]
    after, _ = validate_and_apply(plan, protected_serials)
    before = {p["id"]: p for p in plan["before"]}
    out = []
    changed = False
    for op in plan["operations"]:
        k = op["op"]
        if k == "create":
            p = after[op["id"]]
            out.append((p["start"], p["start"] + p["size"], f"create {op['id']}"))
            for r in op.get("metadata_ranges", []):
                out.append((r["start"], r["end"], f"{op['id']} metadata: {r['why']}"))
            changed = True
        elif k == "format":
            p = after[op["target"]]
            out.append((p["start"], p["start"] + p["size"], f"format {op['target']}"))
        elif k == "delete":
            changed = True  # table entry only; data area is not wiped unless asked
        elif k == "esp-write":
            for f in op["files"]:
                out.append((f["start"], f["end"], f"esp file {f['path']}"))
        elif k == "restore-table":
            for r in op["regions"]:   # exact manifest regions only; no generic GPT ranges are added
                out.append((r["off"], r["off"] + r["len"], RESTORE_LABELS[r["name"]]))
                out.append((r["off"], r["off"] + r["len"], f"restore {r['name']}"))
        elif k == "wipe-table":
            out.append((0, size, "wipe-table (whole device)"))
            changed = True
    if changed:
        ent = -(-GPT_ENTRIES_BYTES // sec) * sec
        out += [(0, sec, "protective MBR"), (sec, 2 * sec, "primary GPT header"),
                (2 * sec, 2 * sec + ent, "primary GPT entries"),
                (size - sec - ent, size - sec, "backup GPT entries"), (size - sec, size, "backup GPT header")]
    return sorted(set(out))


# ---------- dry-run ----------
def fmt(n):
    for u, d in (("GiB", 1 << 30), ("MiB", 1 << 20), ("KiB", 1 << 10)):
        if n >= d and n % d == 0:
            return f"{n // d} {u}"
    return f"{n} B"


def dryrun_text(plan, protected_serials=None):
    after, findings = validate_and_apply(plan, protected_serials)
    d = plan["device"]
    L = ["AXIOVARN INSTALLER DRY RUN - NOTHING WAS WRITTEN",
         f"device      {d['by_id']}  serial {d['serial']}  {fmt(d['size_bytes'])}",
         f"authorized  serial {plan['authorized_device_serial']}",
         f"plan hash   {plan_hash(plan)}", f"before-state digest {before_digest(plan)}", "", "partition diff (before -> after):"]
    restoring = any(o.get("op") == "restore-table" for o in plan["operations"])
    for r in ([] if restoring else diff(plan, after)):
        if r[0] == "~":
            L.append(f"  ~ {r[1]:<8} {r[2]['owner']:<16} {fmt(r[2]['size'])} -> {fmt(r[3]['size'])}")
        else:
            x = r[2]
            L.append(f"  {r[0]} {r[1]:<8} {x['owner']:<16} start {x['start']} size {fmt(x['size'])}" + (f" fs {x['fs']}" if x.get("fs") else ""))
    if restoring:
        L.append("  (not modelled: the table is replaced from the backup manifest; see RESTORES finding)")
    L += ["", "operations:"] + [f"  {i + 1}. {o['op']} {o.get('target') or o.get('id') or ''}".rstrip() for i, o in enumerate(plan["operations"])]
    L += ["", "write allow-list (everything else is denied):"] + [f"  [{s}, {e})  {w}" for s, e, w in write_ranges(plan, protected_serials)]
    L += ["", "findings:"] + ([f"  {k}: {m}" for k, m in findings] or ["  none"])
    destroys = [m for k, m in findings if k in ("DESTROYS", "RESTORES")]
    L += ["", "DESTRUCTIVE: yes - " + "; ".join(destroys) if destroys else "DESTRUCTIVE: no (existing data is not erased)",
          "To apply exactly this plan, supply the hash above. Any change to the plan or the disk invalidates it."]
    return "\n".join(L)


def dryrun_json(plan, protected_serials=None):
    after, findings = validate_and_apply(plan, protected_serials)
    return {"dry_run": True, "plan_hash": plan_hash(plan), "before_digest": before_digest(plan),
            "device": {"by_id": plan["device"]["by_id"], "serial": plan["device"]["serial"]},
            "deterministic": plan.get("deterministic"), "after": sorted(after.values(), key=lambda p: p["start"]),
            "findings": [{"level": k, "message": m} for k, m in findings],
            "write_ranges": [{"start": s, "end": e, "labels": l} for s, e, l in write_range_labels(plan, protected_serials)]}


def check_apply(plan, approved_hash, current_before, protected_serials=None):
    """Gate for the apply step: the plan being applied must hash to what the user approved
    in the dry run AND the live disk snapshot must still equal the plan's before-state
    (guards against a stale plan / TOCTOU change). Raises PlanError otherwise."""
    if normalize_protected(protected_serials) is None:   # also validates the type
        raise PlanError("no authoritative protected list supplied; apply fails closed (pass a list of serials or NO_PROTECTED)")
    h = plan_hash(plan)
    if h != approved_hash:
        raise PlanError(f"plan hash mismatch: plan is {h}, approved {approved_hash}")
    if canonical(current_before) != canonical(plan["before"]):
        raise PlanError("disk state changed since the plan was made (stale plan); re-run dry run")
    validate_and_apply(plan, protected_serials)
    return True


# ---------- converter from `mkfakedisk inspect` (W02) ----------
INSPECT_DEVICE_KEYS = ("by_id", "serial", "size_bytes", "logical_sector", "physical_sector", "table")
INSPECT_PART_KEYS = ("id", "start", "size", "owner", "type", "fs", "guid")


def from_inspect(inspect, operations, authorized_serial):
    """Build a plan from mkfakedisk inspect JSON {device, before}. Keeps type/fs/guid in
    `before` so a swapped partition with identical geometry still makes the plan stale.
    device.protected is carried as an advisory flag only. Pure data; touches no files."""
    d, b = inspect["device"], inspect["before"]
    dev = {k: d[k] for k in INSPECT_DEVICE_KEYS if k in d}
    if "protected" in d:
        dev["protected"] = bool(d["protected"])
    return {"schema": SCHEMA, "device": dev, "authorized_device_serial": authorized_serial,
            "before": [{k: p[k] for k in INSPECT_PART_KEYS if k in p} for p in b],
            "operations": operations}


# ---------- selftest ----------
def _example():
    GiB = 1 << 30
    return {"schema": SCHEMA,
            "device": {"by_id": "/dev/disk/by-id/FAKE-TARGET-0001", "serial": "FAKE-TARGET-0001",
                       "size_bytes": 100 * GiB, "sector_size": 512, "table": "gpt"},
            "authorized_device_serial": "FAKE-TARGET-0001",
            "before": [{"id": "p1", "start": 1 << 20, "size": 512 << 20, "owner": "esp"},
                       {"id": "p2", "start": (1 << 20) + (512 << 20), "size": 40 * GiB, "owner": "foreign-windows"}],
            "operations": [{"op": "create", "id": "n1", "start": 50 * GiB, "size": 8 * GiB, "label": "axiovarn-root"},
                           {"op": "format", "target": "n1", "fs": "ext4"}]}


def selftest():
    ok = 0
    def expect_err(plan, frag):
        nonlocal ok
        try:
            validate_and_apply(plan)
        except PlanError as e:
            assert frag in str(e), (frag, str(e))
            ok += 1
            return
        raise AssertionError("expected PlanError: " + frag)
    p = _example()
    h = plan_hash(p)
    assert plan_hash(json.loads(json.dumps(p))) == h; ok += 1          # stable
    q = copy.deepcopy(p); q["operations"][0]["size"] += 512
    assert plan_hash(q) != h; ok += 1                                   # tamper changes hash
    q = copy.deepcopy(p); q["approval"] = {"x": 1}
    assert plan_hash(q) == h; ok += 1                                   # approval excluded
    assert check_apply(p, h, p["before"], NO_PROTECTED); ok += 1
    try:
        check_apply(p, h, p["before"]); raise AssertionError("apply must fail closed without a protected list")
    except PlanError as e:
        assert "fails closed" in str(e); ok += 1
    try:
        check_apply(p, "sha256:" + "0" * 64, p["before"], NO_PROTECTED); raise AssertionError
    except PlanError: ok += 1
    stale = copy.deepcopy(p["before"]); stale[1]["size"] -= 512
    try:
        check_apply(p, h, stale, NO_PROTECTED); raise AssertionError
    except PlanError: ok += 1
    q = copy.deepcopy(p); q["operations"] = [{"op": "format", "target": "p2", "fs": "ext4"}]
    expect_err(q, "format/reformat of the pre-existing partition")
    q = copy.deepcopy(p); q["operations"] = [{"op": "delete", "target": "p2"}]
    expect_err(q, "confirm_destroy_owner")
    q["operations"][0]["confirm_destroy_owner"] = "foreign-windows"
    _, f = validate_and_apply(q); assert any(k == "OVERRIDE" and "p2" in m for k, m in f); ok += 1
    q = copy.deepcopy(p); q["operations"][0]["start"] = 20 << 30
    expect_err(q, "overlap")
    q = copy.deepcopy(p); q["authorized_device_serial"] = "OTHER"
    expect_err(q, "does not match")
    q = copy.deepcopy(p); q["device"]["by_id"] = "/dev/nvme0n1"
    expect_err(q, "kernel names")
    q = copy.deepcopy(p); q["operations"] = [{"op": "wipe-table"}]
    expect_err(q, "confirm_wipe_serial")
    q["operations"][0]["confirm_wipe_serial"] = "FAKE-TARGET-0001"
    expect_err(q, "partitions not created by Axiovarn exist")
    q["before"] = []
    after, f = validate_and_apply(q); assert f and after == {}; ok += 1
    q["device"]["protected"] = True
    expect_err(q, "protected device")
    q = copy.deepcopy(p); q["operations"] = [{"op": "format", "target": "p1", "fs": "vfat"}]
    expect_err(q, "format/reformat of the pre-existing partition")
    for bad in ("/dev/disk/by-id/../../nvme0n1", "/dev/disk/by-id/nvme0n1", "/dev/disk/by-id/sdb", "nvme1n1",
                "/dev/nvme0n1", "/dev/disk/by-id/FAKE-TARGET-0001/../x", "/dev/disk/by-id/nvme-OTHER_SERIAL",
                "/dev/disk/by-id/FAKE-TARGET-0001-part1", "/dev/disk/by-id/", "/dev/disk/by-id/foo-FAKE-TARGET-0001"):
        q = copy.deepcopy(p); q["device"]["by_id"] = bad
        try:
            validate_and_apply(q); raise AssertionError("accepted " + bad)
        except PlanError:
            ok += 1
    q = copy.deepcopy(p); q["device"]["by_id"] = "/dev/disk/by-id/nvme-Fake_Model_FAKE-TARGET-0001"
    validate_and_apply(q); ok += 1
    q["device"]["by_id"] = "/dev/disk/by-id/wwn-0x5002538d00000000"; validate_and_apply(q); ok += 1
    for path in ("/dev/null", "/dev/nvme0n1"):
        try:
            load_plan(path); raise AssertionError
        except PlanError: ok += 1
    q = copy.deepcopy(p); q["operations"][0]["stack"] = {"type": "luks", "members": ["n1"], "params": {"cipher": "aes-xts-plain64", "kdf": "argon2id", "keyslots": 1}}
    q["operations"][0]["metadata_ranges"] = [{"start": 50 << 30, "end": (50 << 30) + (16 << 20), "why": "LUKS2 header"}]
    validate_and_apply(q); assert plan_hash(q) != h; assert any("LUKS2" in w for _, _, w in write_ranges(q)); ok += 1
    q["operations"][0]["stack"]["params"]["passphrase"] = "x"
    expect_err(q, "looks like a secret")
    q = copy.deepcopy(p); q["operations"][0]["metadata_ranges"] = [{"start": 0, "end": 4096, "why": "bad"}]
    expect_err(q, "outside the partition")
    q = copy.deepcopy(p); q["device"]["size_bytes"] += 1 << 30
    assert plan_hash(q) != h; ok += 1                                   # grown disk => different hash
    q = copy.deepcopy(p); q["device"].update(logical_sector=4096, physical_sector=4096, alignment=1 << 20); del q["device"]["sector_size"]
    validate_and_apply(q); ok += 1
    q = copy.deepcopy(p); q["operations"] = [{"op": "resize", "target": "p2", "new_size": 1}]
    expect_err(q, "unknown op")
    q = copy.deepcopy(p); q["operations"] = [{"op": "esp-write", "target": "p1", "files": [{"path": "EFI/Microsoft/x.efi", "start": 1 << 20, "end": (1 << 20) + 4096}]}]
    expect_err(q, "EFI/axiovarn")
    q["operations"][0]["files"][0]["path"] = "EFI/axiovarn/BOOTX64.EFI"
    validate_and_apply(q); assert any("esp file" in w for _, _, w in write_ranges(q)); ok += 1
    q = copy.deepcopy(p); q["deterministic"] = {"disk_guid": "00000000-0000-0000-0000-000000000001", "timestamp": 0}
    validate_and_apply(q); assert plan_hash(q) != h; ok += 1
    assert before_digest(p).startswith("sha256:"); ok += 1
    names = [w for _, _, l in write_range_labels(p) for w in l]
    assert {"protective MBR", "primary GPT header", "primary GPT entries", "backup GPT entries", "backup GPT header"} <= set(names); ok += 1
    cr = coalesced_ranges(p)
    assert all(a[1] <= b[0] for a, b in zip(cr, cr[1:])), cr; assert (0, 512) in [(a, b) for a, b, _ in cr]; assert any("create n1; format n1" in w for _, _, w in cr); ok += 1
    r = write_ranges(p)
    assert all(not (s < 40 * (1 << 30) + (513 << 20) and e > 1 << 20 and w.startswith(("create", "format"))) for s, e, w in r); ok += 1
    print(f"selftest ok ({ok} checks, host-only, no devices opened)")


def load_protected_file(path):
    """Protected-serials list file, same format as W08's wg_load_protected_file (INV-57):
    one serial per line, '#' comments and blank lines ignored, regular file only, lines at most 254 bytes before the newline,
    at most 64 serials, serials under 96 bytes after trimming spaces/tabs/CR. A file with no serials must contain the single line '!none'. Any other line starting with '!' is refused (reserved for directives). An empty,
    blank, comment-only or truncated file is an error, and '!none' mixed with serials is an error.
    Returns a frozenset of serials, or NO_PROTECTED when '!none' was stated."""
    import stat
    MAX_LINE, MAX_SERIAL, WS = 254, 95, b" \t\r"   # mirrors W08 wguard.c: fgets buffer 255, serial < 96
    try:
        if not stat.S_ISREG(os.stat(path).st_mode):
            raise PlanError("protected-serials list is not a regular file")
        with open(path, "rb") as f:
            raw = f.read()
    except OSError as e:
        raise PlanError(f"protected-serials list unreadable: {e}")
    lines = raw.split(b"\n")
    if lines and lines[-1] == b"":
        lines.pop()          # text after the last newline is also a line; an empty tail is not
    serials, saw_none = [], False
    for ln in lines:
        if len(ln) > MAX_LINE:
            raise PlanError("protected-serials list has an overlong line")
        ln = ln.strip(WS)    # trimming happens before the serial length check
        if not ln or ln.startswith(b"#"):
            continue
        if ln == b"!none":
            saw_none = True
            continue
        if ln.startswith(b"!"):   # '!' lines are directives; only '!none' exists, anything else fails closed
            raise PlanError("protected-serials list has an unknown '!' directive")
        if len(ln) > MAX_SERIAL:
            raise PlanError("protected-serials list has an overlong serial (96 bytes or more)")
        try:
            sv = ln.decode()
        except UnicodeDecodeError:
            raise PlanError("protected-serials list is not valid UTF-8")
        if sv not in serials:   # set semantics: duplicates collapse BEFORE the 64 limit (as W08's C)
            serials.append(sv)
    if len(serials) > 64:
        raise PlanError("protected-serials list has more than 64 entries")
    if not serials and not saw_none:
        raise PlanError("protected-serials list is empty; state '!none' explicitly if nothing is protected")
    if serials and saw_none:
        raise PlanError("protected-serials list mixes '!none' with serials")
    return NO_PROTECTED if saw_none else frozenset(serials)


def _prot(argv):
    if "--protected-serials" in argv:
        k = argv.index("--protected-serials")
        if k + 1 >= len(argv):
            raise PlanError("--protected-serials needs a file")
        return load_protected_file(argv[k + 1])
    return None


def main(argv):
    if len(argv) >= 2 and argv[1] == "selftest":
        return selftest() or 0
    try:
        if len(argv) >= 3 and argv[1] == "dryrun":
            p = load_plan(argv[2])
            print(json.dumps(dryrun_json(p, _prot(argv)), indent=2) if "--json" in argv else dryrun_text(p, _prot(argv)))
        elif len(argv) == 3 and argv[1] == "hash":
            print(plan_hash(load_plan(argv[2])))
        elif len(argv) >= 4 and argv[1] == "check":
            p = load_plan(argv[2])
            prot = _prot(argv)
            if prot is None:
                raise PlanError("check needs --protected-serials FILE (fails closed)")
            validate_and_apply(p, prot)
            if plan_hash(p) != argv[3] and plan_hash(p) != "sha256:" + argv[3]:
                raise PlanError("plan hash mismatch")
            print("ok")
        elif len(argv) >= 3 and argv[1] == "ranges":
            pl = load_plan(argv[2])
            for s, e, w in write_ranges(pl, _prot(argv)):
                print(s, e, w)
        else:
            print(__doc__); return 2
    except PlanError as e:
        print("REFUSED:", e, file=sys.stderr); return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
