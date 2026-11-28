#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""GPT backup/restore prototype. Operates ONLY on regular files (fake disk images).
Refuses block devices, character devices and symlinks. Host-tested only.
restore() writes ONLY through W08's write guard (ctypes, built from WGUARD_SRC or tools/installer/wguard):
allow-list = manifest regions, which must also be GPT metadata ranges; protected-serials list mandatory;
fails closed if the guard cannot be built. backup() only reads."""
import hashlib, json, os, stat, struct, sys, zlib

SECTOR = 512

def _read(path, mode="r"):
    with open(path, mode) as f:
        return f.read()

def _jload(path):
    with open(path) as f:
        return json.load(f)

def open_image(path, mode):
    st = os.lstat(path)
    if not stat.S_ISREG(st.st_mode):
        raise SystemExit(f"refusing {path}: not a regular file (fake images only)")
    return open(path, mode)

def gpt_regions(f, sector=SECTOR):
    size = os.fstat(f.fileno()).st_size
    last = size // sector - 1
    f.seek(sector)
    hdr = f.read(92)
    if hdr[:8] != b"EFI PART":
        raise SystemExit("no GPT header at LBA 1")
    n, esz = struct.unpack_from("<II", hdr, 80)
    alen = n * esz
    asectors = -(-alen // sector)
    return [("pmbr", 0, sector), ("primary_hdr", sector, sector),
            ("primary_array", 2 * sector, asectors * sector),
            ("backup_array", (last - asectors) * sector, asectors * sector),
            ("backup_hdr", last * sector, sector)]

def backup(img, out, disk_id):
    with open_image(img, "rb") as f:
        regs = gpt_regions(f)
        man = {"disk_id": disk_id, "regions": []}
        os.makedirs(out, exist_ok=True)
        for name, off, ln in regs:
            f.seek(off); data = f.read(ln)
            with open(os.path.join(out, name + ".bin"), "wb") as o:
                o.write(data); o.flush(); os.fsync(o.fileno())
            man["regions"].append({"name": name, "off": off, "len": ln,
                                   "sha256": hashlib.sha256(data).hexdigest()})
    with open(os.path.join(out, "manifest.json"), "w") as m:
        json.dump(man, m, indent=1)

_REPO = os.path.join(os.path.dirname(os.path.abspath(__file__)), "wguard")

def load_guard_lib(scratch):
    """Build and load W08's write guard (tools/installer/wguard). Fail closed if unavailable."""
    import ctypes, subprocess
    src = _REPO  # in-repo location first, WGUARD_SRC only as fallback
    if not os.path.isfile(os.path.join(src, "wguard.c")):
        src = os.environ.get("WGUARD_SRC", "")
    c = os.path.join(src, "wguard.c")
    if not src or not os.path.isfile(c):
        raise SystemExit("refused: write guard source not found (set WGUARD_SRC); restore never runs unguarded")
    so = os.path.join(scratch, "libwguard.so")
    r = subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-o", so, c, "-I", src], capture_output=True, text=True)
    if r.returncode != 0:
        raise SystemExit("refused: could not build write guard: " + r.stderr[:200])
    # the guard's C code runs inside this process: make it non-dumpable first (execve would reset it, so do it here)
    libc = ctypes.CDLL(None)
    libc.prctl.argtypes = [ctypes.c_int, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong]
    libc.prctl(4, 0, 0, 0, 0)  # PR_SET_DUMPABLE
    if libc.prctl(3, 0, 0, 0, 0) != 0:
        raise SystemExit("refused: could not make the process non-dumpable before loading the guard")
    lib = ctypes.CDLL(so)
    lib.wg_open.restype = ctypes.c_void_p
    lib.wg_open.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.POINTER(ctypes.c_int)]
    lib.wg_allow.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint64, ctypes.c_char_p]
    lib.wg_set_context.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p]
    lib.wg_load_protected_file.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    lib.wg_seal.argtypes = [ctypes.c_void_p]
    lib.wg_pwrite.restype = ctypes.c_ssize_t
    lib.wg_pwrite.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_uint64]
    lib.wg_sync.argtypes = [ctypes.c_void_p]
    lib.wg_pread.restype = ctypes.c_ssize_t
    lib.wg_pread.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint64]
    lib.wg_close.argtypes = [ctypes.c_void_p]
    return lib

def manifest_digest(bdir):
    """sha256 of the backup manifest: what a restore-table token is bound to."""
    man = _jload(os.path.join(bdir, "manifest.json"))
    return hashlib.sha256(json.dumps(man, sort_keys=True).encode()).hexdigest()

def _zone(name, size, sec=SECTOR):
    """Exact GPT metadata zones (matches W05 plan.py): 128 entries x 128 bytes = 16384-byte arrays."""
    arr = 16384
    return {"pmbr": (0, sec), "primary_hdr": (sec, 2 * sec), "primary_array": (2 * sec, 2 * sec + arr),
            "backup_array": (size - sec - arr, size - sec), "backup_hdr": (size - sec, size)}.get(name)

def _expected_layout_ok(r, size):
    """Manifest regions must be exactly the GPT metadata zones by name. A tampered manifest cannot
    name foreign ranges, shrink or shift a region."""
    z = _zone(r["name"], size)
    return z is not None and (r["off"], r["off"] + r["len"]) == z

def plan_op(bdir, serial):
    """The `restore-table` plan operation (W05 plan.py shape) for this backup."""
    man = _jload(os.path.join(bdir, "manifest.json"))
    return {"op": "restore-table",
            "backup": {"manifest_digest": manifest_digest(bdir), "disk_id": man["disk_id"], "dir_label": os.path.basename(os.path.abspath(bdir))},
            "regions": [{k: r[k] for k in ("name", "off", "len", "sha256")} for r in man["regions"]]}

def _jhash(rec, prev):
    body = json.dumps(rec, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256((prev + body).encode()).hexdigest()

class Journal:
    """Append-only JSONL hash chain on the installer medium (never inside the target image).
    A torn LAST line is ignored; any other damage (bad hash, bad chain) refuses."""
    def __init__(self, path):
        self.path, self.recs, self.prev = path, [], "0" * 64
        if not os.path.exists(path):
            return
        raw = _read(path)
        torn = bool(raw) and not raw.endswith("\n")
        lines = raw.split("\n")
        if not torn:
            lines = lines[:-1]  # drop the empty piece after the final newline
        good = 0
        for i, ln in enumerate(lines):
            try:
                o = json.loads(ln); h = o.pop("hash")
                if o.get("prev") != self.prev or _jhash(o, self.prev) != h:
                    raise ValueError("chain")
            except Exception:
                if torn and i == len(lines) - 1:
                    break  # a torn FINAL line (crash while appending) is ignored and dropped
                raise SystemExit("refused: journal damaged or tampered (not resuming)")
            self.recs.append(o); self.prev = h; good += len(ln) + 1
        if torn:
            with open(path, "r+") as f:
                f.truncate(good)
    def append(self, **rec):
        rec["prev"] = self.prev; rec["seq"] = len(self.recs)
        h = _jhash(rec, self.prev)
        with open(self.path, "a") as f:
            f.write(json.dumps(dict(rec, hash=h), sort_keys=True, separators=(",", ":")) + "\n")
            f.flush(); os.fsync(f.fileno())
        self.recs.append(rec); self.prev = h

def load_authparse():
    """W04's authparse (token registry). In-repo first, AUTHPARSE_SRC as fallback; fail closed."""
    import importlib.util
    here = os.path.dirname(os.path.abspath(__file__))
    for d in (here, os.environ.get("AUTHPARSE_SRC", "")):
        f = os.path.join(d, "authparse.py") if d else ""
        if f and os.path.isfile(f):
            spec = importlib.util.spec_from_file_location("authparse", f)
            m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
            return m
    raise SystemExit("refused: authparse not found (set AUTHPARSE_SRC); restore needs an authorization token")

def restore(img, bdir, by_id, serial, protected_file, audit_log, scratch,
            registry, token, plan_hash, serial_fn, journal_path=None):
    """Restore GPT regions from a backup, only through the write guard (INV-19/20/22/52) and only
    with a valid single-use authorization token (INV-07, INV-11, INV-12).
    - the token (W04 TokenRegistry) is consumed after the guard is sealed and before it is armed;
      it binds (restore-table, by_id, serial, plan_hash, manifest digest) (W04 authparse);
    - the guard's pre-write hook re-checks (INV-04): same file (dev+inode, regular, not swapped) and
      serial_fn() == serial, before EVERY write;
    - guard allow-list = manifest regions that are also GPT metadata by layout; protected list mandatory.
    """
    import ctypes
    load_authparse()  # fail closed early if authparse is missing
    if not journal_path or os.path.abspath(journal_path) == os.path.abspath(img):
        raise SystemExit("refused: a journal path outside the image is required")
    man = _jload(os.path.join(bdir, "manifest.json"))
    if man["disk_id"] != serial:
        raise SystemExit("refused: disk identity differs from manifest")
    st0 = os.lstat(img)
    if not stat.S_ISREG(st0.st_mode):
        raise SystemExit("refused: not a regular file (fake images only)")
    ident = (st0.st_dev, st0.st_ino)
    size = st0.st_size
    datas = []
    for r in man["regions"]:  # verify everything BEFORE writing anything
        if not _expected_layout_ok(r, size):
            raise SystemExit(f"refused: manifest region {r['name']} is outside GPT metadata ranges")
        d = _read(os.path.join(bdir, r["name"] + ".bin"), "rb")
        if len(d) != r["len"] or hashlib.sha256(d).hexdigest() != r["sha256"]:
            raise SystemExit(f"refused: backup region {r['name']} corrupt")
        datas.append((r, d))
    msha = hashlib.sha256(json.dumps(man, sort_keys=True).encode()).hexdigest()
    J = Journal(journal_path)
    if J.recs:  # resume only for the identical plan hash, device identity and manifest (INV-53)
        st = J.recs[0]
        if (st.get("step"), st.get("plan_hash"), st.get("serial"), st.get("manifest")) != ("START", plan_hash, serial, msha):
            raise SystemExit("refused: journal belongs to another plan, device or backup; not resuming")
    lib = load_guard_lib(scratch)
    state = {"armed": False}
    PRE = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint64, ctypes.c_uint64)
    lib.wg_set_precheck.argtypes = [ctypes.c_void_p, PRE, ctypes.c_void_p]

    def precheck(ctx, op_, off, ln):
        try:
            st = os.lstat(img)
            if (st.st_dev, st.st_ino) != ident or not stat.S_ISREG(st.st_mode):
                return 1
            if serial_fn() != serial:
                return 1
        except Exception:
            return 1
        return 0 if state["armed"] else 1
    cb = PRE(precheck)  # keep a reference for the lifetime of the guard
    afd = os.open(audit_log, os.O_WRONLY | os.O_APPEND | os.O_CREAT, 0o600)
    try:
        err = ctypes.c_int(0)
        g = lib.wg_open(img.encode(), afd, ctypes.byref(err))
        if not g:
            raise SystemExit(f"refused by guard open: {err.value}")
        try:
            if lib.wg_set_context(g, serial.encode(), plan_hash.encode()) != 0:
                raise SystemExit("refused: guard context")
            if lib.wg_load_protected_file(g, protected_file.encode()) != 0:
                raise SystemExit("refused: protected-serials list missing or invalid")
            for r, _ in datas:
                if lib.wg_allow(g, r["off"], r["len"], r["name"].encode()) != 0:
                    raise SystemExit("refused: guard allow")
            if lib.wg_set_precheck(g, cb, None) != 0:
                raise SystemExit("refused: guard precheck hook")
            rc = lib.wg_seal(g)
            if rc != 0:
                raise SystemExit(f"refused by guard seal: {rc} (device protected or list missing)")
            try:
                registry.consume(token, "restore-table", by_id, serial, plan_hash, manifest_digest=msha)
            except Exception as e:  # any failure (incl. AuthError from the caller's authparse copy) refuses
                raise SystemExit(f"refused: authorization token: {e}")
            state["armed"] = True
            if not J.recs:
                J.append(step="START", plan_hash=plan_hash, serial=serial, manifest=msha)
            else:
                J.append(step="RESUME")
            for r, d in datas:
                buf = ctypes.create_string_buffer(len(d))
                if lib.wg_pread(g, buf, len(d), r["off"]) == len(d) and buf.raw == d:
                    J.append(step="DONE", region=r["name"], note="already matches")  # idempotent skip
                    continue
                J.append(step="INTENT", region=r["name"], off=r["off"], len=r["len"], sha256=r["sha256"])
                if lib.wg_pwrite(g, d, len(d), r["off"]) != len(d):
                    J.append(step="FAILED", region=r["name"])
                    raise SystemExit(f"guard refused or failed write of {r['name']}")
                lib.wg_sync(g)
                lib.wg_pread(g, buf, len(d), r["off"])  # verify after write (section 4.4)
                if buf.raw != d:
                    J.append(step="FAILED", region=r["name"], note="read-back mismatch")
                    raise SystemExit(f"read-back mismatch for {r['name']}")
                J.append(step="DONE", region=r["name"])
            J.append(step="COMMIT")
        finally:
            lib.wg_close(g)
    finally:
        os.close(afd)

if __name__ == "__main__":
    a = sys.argv[1:]
    if len(a) == 4 and a[0] == "backup": backup(a[1], a[2], a[3])
    else: sys.exit("usage: ptbackup.py backup IMAGE BACKUPDIR DISK_ID  (restore is API only: it needs an in-process authorization token, INV-07)")
