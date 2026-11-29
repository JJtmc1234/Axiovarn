#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Axiovarn installer apply driver prototype (T015 / W04). FAKE IMAGE FILES ONLY.

Chain, in order, failing closed at every step (INV-57 end to end):
  image/identity checks -> strict protected list -> plan.check_apply (plan hash,
  live "before" state, list REQUIRED) -> authparse (typed confirmation or
  unattended flags, per operation class, per-partition overrides, TTL, single
  use tokens) -> W08 write guard (needs the same list, refuses a protected
  device, allow-list = plan.write_ranges only) -> writes -> audit log.

Subcommands (CLI contract proposed by W11, JSON on stdout, exit 0 ok, 3 refused, 2 usage):
  authorize  validate everything and the confirmations, write nothing.
             No token is printed: tokens live only in the process memory (INV-12),
             so `apply` re-checks the confirmations itself.
  apply      run the whole chain and write. --dry-run: no write, no guard opened,
             image sha256 reported before and after.

What apply writes: only a labelled marker sector at the start of each planned data
range. Writing a real GPT or a real filesystem is NOT implemented, so this is a
host-tested model of the authorization/guard chain, not an installer.

Never opens /dev, refuses symlinked images, resolves the device through a by-id
directory (a fake /dev/disk/by-id) by name and serial, never by a kernel name.
"""
import argparse
import ctypes
import hashlib
import importlib.util
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))


def _load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


auth = _load("authparse", os.path.join(HERE, "authparse.py"))
plan_mod = _load("plan", os.path.join(HERE, "plan.py"))

EXIT_OK, EXIT_USAGE, EXIT_REFUSED = 0, 2, 3
OP_CLASS = {"create": "create-partition", "format": "format", "delete": "delete-partition",
            "wipe-table": "wipe-device", "esp-write": "write-bootloader", "restore-table": "restore-table"}
MAX_PLAN_BYTES = 256 * 1024     # a real plan is a few KiB; larger files are refused unread
MARKER = b"AXIOVARN-APPLY-MARKER (fake image, prototype)\n"


class Refused(Exception):
    def __init__(self, code, detail=""):
        super().__init__(code)
        self.code, self.detail = code, detail


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


# ---------- protected list (parsed by W05's plan.load_protected_file, same rules as W08's guard) ----------
def read_protected_list(path):
    """Shared grammar (tests/installer/vectors/protected-list.json): one serial per line,
    '#' lines and blanks ignored, a list with no serials must say '!none', everything else
    that is empty, unreadable, truncated, mixed or over a limit is REFUSED. A failed read
    NEVER becomes an empty list: only an explicit '!none' returns NO_PROTECTED."""
    if path is None:
        raise Refused("NO_PROTECTED_LIST", "no --protected-serials given")
    try:
        got = plan_mod.load_protected_file(path)
    except plan_mod.PlanError as e:
        raise Refused("PROTECTED_LIST_INVALID", str(e))
    if type(got).__name__ == "_NoProtected":
        return auth.NO_PROTECTED      # load_protected_file returns the sentinel only for an explicit '!none'
    try:
        return auth.protected_set(sorted(got))   # exact serials, compared by equality, never as a substring
    except auth.AuthError as e:
        raise Refused("PROTECTED_LIST_INVALID", str(e))


# ---------- device resolution (image files only) ----------
def resolve_image(by_id_dir, by_id_name, image_arg):
    if auth.KERNEL_NAME.fullmatch(by_id_name or ""):
        raise Refused("IDENTITY", "kernel device names are never identifiers")
    link = os.path.join(by_id_dir, by_id_name)
    try:
        real = os.path.realpath(link, strict=True)
    except OSError as e:
        raise Refused("IDENTITY", f"by-id entry does not resolve: {e}")
    if image_arg is not None and os.path.realpath(image_arg) != real:
        raise Refused("IDENTITY", "--image does not match what the by-id entry points to")
    if real == "/dev" or real.startswith("/dev/"):
        raise Refused("IMAGE", "devices under /dev are never opened")
    st = os.lstat(real)
    if not stat.S_ISREG(st.st_mode):
        raise Refused("IMAGE", "not a regular file")
    return real, (st.st_dev, st.st_ino)


def read_sidecar(image):
    side = os.path.splitext(image)[0] + ".json"
    try:
        with open(side, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError) as e:
        raise Refused("IDENTITY", f"fake-disk metadata unreadable: {e}")


def live_before(image):
    mk = os.environ.get("MKFAKEDISK", os.path.join(HERE, "mkfakedisk"))
    r = subprocess.run([sys.executable, "-I", mk, "inspect", image], capture_output=True, text=True)
    if r.returncode != 0:
        raise Refused("IDENTITY", "could not read the live disk state: " + r.stderr.strip()[:200])
    return json.loads(r.stdout)["before"]


# ---------- audit ----------
class Audit:
    def __init__(self, path):
        if not path:
            raise Refused("AUDIT", "--audit-log is mandatory")
        if path.startswith("/dev/"):
            raise Refused("AUDIT", "audit log may not be under /dev")
        try:
            self.fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_APPEND | os.O_NOFOLLOW, 0o600)
        except OSError as e:
            raise Refused("AUDIT", f"audit log not writable: {e}")

    def log(self, event, **kw):
        line = json.dumps({"t": round(time.time(), 3), "src": "apply_driver", "event": event, **kw},
                          sort_keys=True) + "\n"
        os.write(self.fd, line.encode())

    def close(self):
        os.close(self.fd)


# ---------- authorization ----------
def needed_ops(plan):
    return sorted({OP_CLASS[o["op"]] for o in plan["operations"]})


def restore_op(plan):
    """The plan's restore-table op, or None. The plan engine allows it only as the sole op."""
    for o in plan["operations"]:
        if o["op"] == "restore-table":
            return o
    return None


def foreign_deletes(plan):
    owners = {p["id"]: p.get("owner") for p in plan["before"]}
    return [(o["target"] if "target" in o else o["id"], owners.get(o.get("target", o.get("id"))))
            for o in plan["operations"] if o["op"] == "delete" and owners.get(o.get("target", o.get("id"))) != "axiovarn"]


def authorize(args, plan, by_id, serial, phash, protected, registry):
    """Returns {op_class: token}. Raises Refused. Unattended flags and typed
    confirmations are mutually exclusive."""
    ops = needed_ops(plan)
    fdel = foreign_deletes(plan)
    prot = protected
    tokens, otokens = {}, []
    rop = restore_op(plan)
    md = rop["backup"]["manifest_digest"] if rop else None
    try:
        if args.unattended:
            if args.confirm or args.override_confirm:
                raise Refused("AUTH", "unattended and typed confirmation are mutually exclusive")
            if fdel:
                raise Refused("AUTH", "unattended runs can never delete a foreign partition (overrides are interactive only)")
            u = auth.parse_unattended(args.unattended_argv, prot)
            if u["device"] != by_id or u["serial"] != serial or u["plan_hash"] != phash.split(":")[-1]:
                raise Refused("AUTH", "unattended flags do not name this device, serial and plan hash exactly")
            if u.get("manifest_digest") != md:
                raise Refused("AUTH", "unattended --manifest-digest must equal the plan's backup manifest digest")
            if sorted(u["ops"]) != ops:
                raise Refused("AUTH", "authorized operations differ from the plan's: " + ",".join(ops))
        else:
            confirms = list(args.confirm or [])
            if len(confirms) != len(ops):
                raise Refused("AUTH", "one --confirm per operation class is required: " + ",".join(ops))
            for op in ops:
                line = auth.expected_phrase(op, by_id, serial, md if op in auth.MANIFEST_OPS else None)
                # exact match only; if the line is absent the first confirmation is checked
                # (and refused by authparse), so there is no default-yes path
                auth.check_typed(line if line in confirms else (confirms[0] if confirms else None),
                                 op, by_id, serial, prot, manifest_digest=md if op in auth.MANIFEST_OPS else None)
            for pid, owner in fdel:
                lines = [l for l in (args.override_confirm or [])
                         if l == auth.override_phrase(owner, by_id, serial, pid)]
                if not lines:
                    raise Refused("AUTH", f"foreign partition {pid} ({owner}) needs its own --override-confirm")
                auth.check_override_typed(lines[0], owner, by_id, serial, pid, prot)
            if len(args.override_confirm or []) != len(fdel):
                raise Refused("AUTH", "override confirmations given that the plan does not need")
        for op in ops:
            tokens[op] = registry.issue(op, by_id, serial, phash, protected_serials=prot,
                                        manifest_digest=md if op in auth.MANIFEST_OPS else None)
        for pid, owner in fdel:
            otokens.append((registry.issue_override(owner, by_id, serial, pid, phash, protected_serials=prot), owner, pid))
    except auth.AuthError as e:
        raise Refused("AUTH", str(e))
    return tokens, otokens


# ---------- guard (ctypes over W08's wguard.c, built into scratch) ----------
PR_GET_DUMPABLE = 3
PR_SET_DUMPABLE = 4


def make_nondumpable(libc=None):
    """The guard's C code runs inside this process. Make it non-dumpable (a fault must not core-dump and
    pop up on the desktop) and refuse unless PR_GET_DUMPABLE reads back 0. execve resets the flag,
    so this has to run here, immediately before the library is loaded."""
    import resource
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    libc = libc or ctypes.CDLL(None)
    libc.prctl.argtypes = [ctypes.c_int, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong]
    libc.prctl(PR_SET_DUMPABLE, 0, 0, 0, 0)
    if libc.prctl(PR_GET_DUMPABLE, 0, 0, 0, 0) != 0:
        raise Refused("GUARD", "could not make the process non-dumpable before loading the guard")


def build_guard(scratch):
    src = os.path.join(HERE, "wguard", "wguard.c")
    so = os.path.join(scratch, "libwguard.so")
    # Opt-in build cache (tests only): APPLY_DRIVER_GUARD_CACHE=dir reuses a .so keyed by the sha256 of
    # wguard.c and wguard.h. The default is a fresh build on every run.
    cache = os.environ.get("APPLY_DRIVER_GUARD_CACHE")
    if cache:
        key = hashlib.sha256()
        for fn in ("wguard.c", "wguard.h"):
            with open(os.path.join(HERE, "wguard", fn), "rb") as f:
                key.update(f.read())
        so = os.path.join(cache, f"libwguard-{key.hexdigest()[:16]}.so")
    if not (cache and os.path.exists(so)):
        tmp = so + f".{os.getpid()}.tmp" if cache else so
        r = subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-I", os.path.dirname(src), "-o", tmp, src],
                           capture_output=True, text=True)
        if r.returncode != 0:
            raise Refused("GUARD", "could not build the write guard: " + r.stderr[:200])
        if cache:
            os.replace(tmp, so)
    make_nondumpable()
    L = ctypes.CDLL(so)
    L.wg_open.restype = ctypes.c_void_p
    L.wg_open.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.POINTER(ctypes.c_int)]
    L.wg_allow.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint64, ctypes.c_char_p]
    L.wg_set_context.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p]
    L.wg_load_protected_file.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    L.wg_set_align.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    PRE = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint64, ctypes.c_uint64)
    L.wg_set_precheck.argtypes = [ctypes.c_void_p, PRE, ctypes.c_void_p]
    L.wg_seal.argtypes = [ctypes.c_void_p]
    L.wg_pwrite.restype = ctypes.c_ssize_t
    L.wg_pwrite.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_uint64]
    L.wg_sync.argtypes = [ctypes.c_void_p]
    L.wg_close.argtypes = [ctypes.c_void_p]
    return L, PRE


def data_ranges(plan, protected):
    """Planned ranges split into (allow-list, data ranges to place a marker in).
    Identical ranges with different labels are coalesced (W08 refuses overlaps)."""
    seen = {}
    for s, e, why in plan_mod.write_ranges(plan, protected):
        seen.setdefault((s, e), why)
    allow = sorted((s, e, w) for (s, e), w in seen.items())
    table = ("protective MBR", "primary GPT", "backup GPT")
    data = [(s, e, w) for s, e, w in allow if not w.startswith(table)]
    return allow, data


def run_guard(args, plan, image, ident, by_id, serial, phash, protected_path, sector, allow, data,
              by_id_dir, audit, scratch):
    L, PRE = build_guard(scratch)
    err = ctypes.c_int(0)
    g = L.wg_open(image.encode(), audit.fd, ctypes.byref(err))
    if not g:
        raise Refused("GUARD", f"guard refused to open the image (code {err.value})")
    state = {"armed": False}

    def precheck(ctx, op, off, ln):
        # TOCTOU: the by-id name must still lead to the same file and the sidecar serial must be unchanged
        try:
            st = os.lstat(image)
            if (st.st_dev, st.st_ino) != ident or not stat.S_ISREG(st.st_mode):
                return 1
            if os.stat(os.path.join(by_id_dir, by_id)).st_ino != ident[1]:
                return 1
            if read_sidecar(image).get("serial") != serial:
                return 1
        except (OSError, Refused):
            return 1
        return 0 if state["armed"] else 1

    cb = PRE(precheck)
    try:
        for s, e, w in allow:
            rc = L.wg_allow(g, s, e - s, w.encode()[:60])
            if rc:
                raise Refused("GUARD", f"allow-list rejected range {s}-{e} (code {rc})")
        # the guard gets the SAME list file; a failed load never becomes an empty list (INV-57)
        rc = L.wg_load_protected_file(g, protected_path.encode())
        if rc:
            raise Refused("PROTECTED_LIST_INVALID", f"guard rejected the list file (code {rc})")
        # device_id for the protected check is the SERIAL (matching key), plan hash goes into every audit line
        if L.wg_set_context(g, serial.encode(), phash.encode()) or L.wg_set_align(g, sector) or \
                L.wg_set_precheck(g, cb, None):
            raise Refused("GUARD", "could not configure the guard")
        rc = L.wg_seal(g)
        if rc == -14:
            raise Refused("DEVICE_PROTECTED", "the guard refuses a device on the protected list")
        if rc:
            raise Refused("GUARD", f"guard refused to seal (code {rc})")
        # tokens were consumed by the caller immediately before this point
        state["armed"] = True
        marker = (MARKER + phash.encode()).ljust(sector, b"\0")[:sector]
        written = []
        for s, e, w in data:
            n = L.wg_pwrite(g, marker, sector, s)
            if n != sector:
                raise Refused("GUARD", f"guard denied the write at {s} (code {n})")
            written.append({"offset": s, "length": sector, "range": w})
        L.wg_sync(g)
        return written
    finally:
        L.wg_close(g)


# ---------- restore-table: same chain, then W12's ptbackup.restore (one guard per run) ----------
def run_restore(args, plan, image, by_id, serial, phash, registry, token, img_before, audit, scratch):
    rop = restore_op(plan)
    pt = _load("ptbackup", os.path.join(HERE, "ptbackup.py"))
    if not args.backup_dir:
        raise Refused("RESTORE", "--backup-dir is required for restore-table")
    if not args.journal or os.path.abspath(args.journal) == os.path.abspath(image) or \
            os.path.abspath(args.journal).startswith("/dev/"):
        raise Refused("RESTORE", "--journal must name a file outside the image")
    try:
        md = pt.manifest_digest(args.backup_dir)
        with open(os.path.join(args.backup_dir, "manifest.json"), encoding="utf-8") as f:
            man = json.load(f)
    except (OSError, ValueError) as e:
        raise Refused("RESTORE", f"backup manifest unreadable: {e}")
    if md != rop["backup"]["manifest_digest"]:
        raise Refused("RESTORE", "backup manifest digest differs from the one in the plan")
    if man.get("disk_id") != serial or rop["backup"].get("disk_id") != serial:
        raise Refused("SERIAL_MISMATCH", "backup was taken from another disk")
    want = sorted((r["name"], r["off"], r["len"], r["sha256"]) for r in rop["regions"])
    have = sorted((r["name"], r["off"], r["len"], r["sha256"]) for r in man["regions"])
    if want != have:
        raise Refused("RESTORE", "plan regions differ from the backup manifest regions")
    audit.log("restore-start", plan_hash=phash, manifest=md, journal=os.path.basename(args.journal))
    try:
        pt.restore(image, args.backup_dir, by_id, serial, args.protected_serials, args.audit_log, scratch,
                   registry, token, phash, lambda: read_sidecar(image).get("serial"), journal_path=args.journal)
    except SystemExit as e:
        audit.log("restore-refused", detail=str(e)[:200])
        raise Refused("RESTORE", str(e))
    audit.log("restored", plan_hash=phash, regions=len(rop["regions"]))
    return {"ok": True, "plan_hash": phash, "restored": sorted(r["name"] for r in rop["regions"]),
            "manifest_digest": md, "image_sha256_before": img_before, "image_sha256_after": sha256_file(image)}


# ---------- main flow ----------
def run(args):
    audit = Audit(args.audit_log)
    scratch = tempfile.mkdtemp(prefix="drv-", dir=_scratch_base())
    try:
        return _run(args, audit, scratch)
    finally:
        shutil.rmtree(scratch, True)
        audit.close()


def _scratch_base():
    b = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
    os.makedirs(b, exist_ok=True)
    return b


def _run(args, audit, scratch):
    try:
        if os.path.getsize(args.plan) > MAX_PLAN_BYTES:
            raise Refused("PLAN", f"plan file larger than {MAX_PLAN_BYTES} bytes")
        plan = plan_mod.load_plan(args.plan)
        dev = plan["device"]
        by_id_name = os.path.basename(dev["by_id"])
        serial = dev["serial"]
        if not isinstance(plan.get("operations"), list) or not isinstance(plan.get("before"), list):
            raise ValueError("plan lacks operations or before lists")
    except (plan_mod.PlanError, Refused):
        raise
    except (ValueError, TypeError, KeyError, AttributeError, RecursionError, UnicodeError, OSError) as e:
        # hostile or malformed plan files are refused, never a traceback (W11 finding)
        raise Refused("PLAN", f"plan file unusable: {type(e).__name__}")
    dev = plan["device"]
    by_id_name = os.path.basename(dev["by_id"])
    serial = dev["serial"]
    image, ident = resolve_image(args.by_id_dir, by_id_name, args.image)
    audit.log("start", cmd=args.cmd, device=by_id_name, serial=serial, dry_run=bool(args.dry_run))
    side = read_sidecar(image)
    if side.get("serial") != serial or plan.get("authorized_device_serial") != serial:
        raise Refused("SERIAL_MISMATCH", "plan, authorized serial and device metadata disagree")
    protected = read_protected_list(args.protected_serials)        # INV-57: no list, no apply
    pset = auth.protected_set(protected)          # frozenset of exact serials (empty only for NO_PROTECTED)
    plan_prot = plan_mod.NO_PROTECTED if not pset else pset   # the form plan.py accepts
    if serial in pset:
        audit.log("refused", code="DEVICE_PROTECTED", serial=serial)
        raise Refused("DEVICE_PROTECTED", "this device is on the protected list; nothing was opened for writing")
    img_before = sha256_file(image)
    try:
        phash = plan_mod.plan_hash(plan)
        if args.cmd == "apply" or args.plan_hash:
            plan_mod.check_apply(plan, args.plan_hash or "", live_before(image), plan_prot)
        else:
            plan_mod.validate_and_apply(plan, plan_prot)
    except plan_mod.PlanError as e:
        msg = str(e)
        raise Refused("STALE" if ("hash" in msg or "stale" in msg) else "PLAN", msg)
    if args.dry_run:
        out = {"ok": True, "dry_run": True, "plan_hash": phash, "writes": 0,
               "image_sha256_before": img_before, "image_sha256_after": sha256_file(image),
               "plan": plan_mod.dryrun_json(plan, plan_prot)}
        audit.log("dry-run", plan_hash=phash)
        return out
    registry = auth.TokenRegistry()
    tokens, otokens = authorize(args, plan, by_id_name, serial, phash, protected, registry)
    ops = needed_ops(plan)
    if args.cmd == "authorize":
        audit.log("authorized", ops=ops, plan_hash=phash)
        return {"ok": True, "authorized": True, "ops": ops, "plan_hash": phash,
                "note": "tokens are in-process only (INV-12); apply re-checks the confirmations"}
    if restore_op(plan):
        return run_restore(args, plan, image, by_id_name, serial, phash, registry, tokens["restore-table"],
                           img_before, audit, scratch)
    # consume every token immediately before the first write (single use, bound to op+device+serial+plan)
    try:
        for op, tok in tokens.items():
            registry.consume(tok, op, by_id_name, serial, phash)
        for tok, owner, pid in otokens:
            registry.consume_override(tok, owner, by_id_name, serial, pid, phash)
    except auth.AuthError as e:
        raise Refused("AUTH", str(e))
    sector = dev.get("logical_sector", dev.get("sector_size", 512))
    allow, data = data_ranges(plan, plan_prot)
    written = run_guard(args, plan, image, ident, by_id_name, serial, phash, args.protected_serials,
                        sector, allow, data, args.by_id_dir, audit, scratch)
    audit.log("applied", plan_hash=phash, writes=len(written))
    return {"ok": True, "plan_hash": phash, "writes": len(written), "written": written,
            "image_sha256_before": img_before, "image_sha256_after": sha256_file(image),
            "note": "marker sectors only; real GPT/filesystem writing is not implemented"}


def build_parser():
    p = argparse.ArgumentParser(prog="apply_driver", description=__doc__.split("\n")[0])
    sub = p.add_subparsers(dest="cmd", required=True)
    for name in ("authorize", "apply"):
        s = sub.add_parser(name)
        s.add_argument("--by-id-dir", required=True, help="fake /dev/disk/by-id directory")
        s.add_argument("--image", help="optional; must equal what the by-id entry resolves to")
        s.add_argument("--plan", required=True)
        s.add_argument("--plan-hash", help="hash approved in the dry run (required for apply)")
        s.add_argument("--protected-serials", help="authoritative protected list file (required)")
        s.add_argument("--audit-log", required=True)
        s.add_argument("--confirm", action="append", help="typed confirmation line, one per operation class")
        s.add_argument("--override-confirm", action="append", help="typed per-partition override line")
        s.add_argument("--dry-run", action="store_true")
        s.add_argument("--unattended", action="store_true")
        s.add_argument("--authorize-device")
        s.add_argument("--authorize-serial")
        s.add_argument("--authorize-op", action="append")
        s.add_argument("--manifest-digest", help="unattended restore-table: digest of the backup manifest")
        s.add_argument("--backup-dir", help="restore-table: directory made by ptbackup backup")
        s.add_argument("--journal", help="restore-table: journal file on the installer medium, never inside the image")
        s.add_argument("--serial", help="accepted for the W11 contract; must equal the plan serial")
    return p


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    try:
        args = build_parser().parse_args(argv)
    except SystemExit as e:
        return EXIT_USAGE if e.code else EXIT_OK
    # unattended flags go through authparse's strict parser verbatim
    args.unattended_argv = []
    if args.unattended:
        args.unattended_argv = ["--unattended"]
        if args.authorize_device is not None:
            args.unattended_argv.append(f"--authorize-device={args.authorize_device}")
        if args.authorize_serial is not None:
            args.unattended_argv.append(f"--authorize-serial={args.authorize_serial}")
        if args.plan_hash is not None:
            args.unattended_argv.append(f"--plan-hash={args.plan_hash}")
        if args.manifest_digest is not None:
            args.unattended_argv.append(f"--manifest-digest={args.manifest_digest}")
        args.unattended_argv += [f"--authorize-op={o}" for o in (args.authorize_op or [])]
    try:
        if args.cmd == "apply" and not args.dry_run and not args.plan_hash:
            raise Refused("STALE", "apply needs --plan-hash (the hash shown by the dry run)")
        if args.serial is not None:
            pl = plan_mod.load_plan(args.plan)
            if args.serial != pl["device"]["serial"]:
                raise Refused("SERIAL_MISMATCH", "--serial does not match the plan")
        out = run(args)
        print(json.dumps(out, indent=2, sort_keys=True))
        return EXIT_OK
    except Refused as e:
        print(json.dumps({"refused": e.code, "detail": e.detail}, sort_keys=True))
        return EXIT_REFUSED
    except plan_mod.PlanError as e:
        print(json.dumps({"refused": "PLAN", "detail": str(e)}, sort_keys=True))
        return EXIT_REFUSED
    except (Exception, RecursionError) as e:   # never a traceback: an unexpected error is a refusal (fail closed)
        print(json.dumps({"refused": "INTERNAL", "detail": type(e).__name__}, sort_keys=True))
        return EXIT_REFUSED


if __name__ == "__main__":
    sys.exit(main())
