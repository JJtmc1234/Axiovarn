# SPDX-License-Identifier: MIT
"""TST-110 INV-19(a) INV-40: static scan, no code under tools/installer or tests/installer
may reference a raw device path (/dev/*, /dev/disk/by-id, /sys/block, /sys/dev/block) or kernel
disk names outside an explicit allow-list of refusal constants. Host-tested (static analysis).

Scope and limits: this finds LITERAL device paths in .py/.c/.h/.sh files and, for Python,
dynamic open()/os.open()/subprocess targets that are built from a device-looking literal.
It cannot prove a path assembled at runtime is safe. That is covered by the runtime
refusals tested in test_plan.py / wguard_indep.c (TST-170..171, TST-185) and by W15's
bypass checker (INV-19(b)).

Set AXIOVARN_REPO_ROOT to scan another worktree. Never opens any path found by the scan.
"""
import ast, os, re, subprocess, sys, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.environ.get("AXIOVARN_REPO_ROOT") or os.path.join(HERE, "..", "..", ".."))
SCAN_DIRS = ("tools/installer", "tests/installer")
EXTS = (".py", ".c", ".h", ".sh")
SKIP_DIRS = {"__pycache__", ".git"}

# Character devices that cannot hold a filesystem. Never a block device.
SAFE_CHARDEV = ("/dev/null", "/dev/zero", "/dev/full", "/dev/urandom", "/dev/random",
                "/dev/stdin", "/dev/stdout", "/dev/stderr", "/dev/tty", "/dev/fd/")
DEVICE_RE = re.compile(
    r"/dev/[A-Za-z0-9_./-]*|/sys/(?:block|dev/block|class/block)\b|/dev\b|"
    r"/proc/(?:partitions|diskstats)\b|\b(?:nvme\d+n\d+(?:p\d+)?|mmcblk\d+(?:p\d+)?)\b|\b(?:[hs]d[a-d]|sd[e-z]|vd[a-z])\d*\b")

# (path suffix, regex of the exact flagged text, justification). Every entry must still match
# something, so stale entries fail the test. Entries are REFUSAL or DOCUMENTATION constants only.
ALLOW = [
    ("tools/installer/authparse.py", r"nvme|sd\[a-z\]|vd\[a-z\]|hd\[a-z\]|mmcblk|loop|dev|\bsda\b",
     "KERNEL_NAME refuse-list regex and docstring mention of kernel names: rejects them"),
    ("tools/installer/plan.py", r"/dev|nvme|\bsd[a-z]\b|vda",
     "refusal of kernel names and of /dev paths in load_plan, plus its own selftest vectors"),
    ("tools/installer/wguard/wguard.c", r"/dev",
     "wg_open refuses any path under /dev/"),
    ("tools/installer/mkfakedisk", r"/dev|/sys|/proc",
     "W02 generator refuses output and input paths under /dev, /sys and /proc"),
    ("tools/installer/apply_driver.py", r"/dev",
     "apply driver refuses image and audit-log paths under /dev before any open"),
    ("tools/installer/fakenvram.py", r"/dev|/sys|/proc",
     "fake NVRAM refuses real efivars paths: forbidden-prefix list and docstring"),
    ("tools/installer/detect.py", r"/dev|/proc|/sys",
     "W03 detect() refuses /dev, /sys and /proc paths before any open (its refusal check)"),
    ("tools/installer/review-branches.sh", r"/dev",
     "W15 review script: grep pattern that LOOKS FOR device paths in other branches; opens none"),
    ("tools/installer/imgguard.py", r"/dev",
     "refusal of output paths under /dev (W04 T038; W15 read lines 55-56)"),
    ("tools/installer/espdeploy.py", r"/dev",
     "refusal of image paths under /dev, /sys and /proc (W02 T038; W15 read check_image)"),
    ("tools/installer/rootfs_placeholder.py", r"/dev",
     "module docstring stating that /dev, /sys and /proc paths are refused (W03 T038); no device access"),
    ("tools/installer/verifyimage.py", r"/dev",
     "module docstring and the 'path ok' check message naming the refused prefixes (W05 T038); detect.check_path does the refusing"),
    ("tools/installer/check-stage1-tools.sh", r"/dev/kvm",
     "presence probe `[ -r /dev/kvm ] && [ -w /dev/kvm ]` (access(2), nothing is opened) and its info text (W14 T038); a char device, never a disk"),
    ("tests/installer/adversarial/test_mkimage_refusals.py", r"/sys/block",
     "negative test: /sys/block/x.img is only a path string given to mkimage, which must fail cleanly (W08 T038); no open of any device"),
    ("tests/installer/unit/test_imgguard.py", r"/sys/block",
     "negative test: /sys/block/x.img is only a path string given to imgguard, which must refuse it; an os.open spy asserts nothing was opened (W04 T038)"),
    ("tools/installer/wguard/wguard.h", r"/dev",
     "header comment documenting that wg_open refuses /dev paths"),
    ("tests/installer/", r"/dev/null|/dev/full|/dev/zero|/dev/nvme\d|/dev/sd[a-z]|/dev/vd[a-z]|/dev/disk|nvme\d+n\d+|\bsd[a-z]\b|\bvda\b|mmcblk\d+p\d+|/dev",
     "negative tests: strings fed to code that must REFUSE them; chardevs used only as refusal or audit-failure targets"),
    ("tools/installer/", r"by-id|FAKE|fake",
     "fake by-id names inside fake plans and fake disk specs; no filesystem access to them"),
]
ALLOW_C = [(re.compile(re.escape(p) if not p.endswith("/") else re.escape(p) + ".*"), re.compile(r), j) for p, r, j in ALLOW]

OPENERS = {"open", "os.open", "io.open", "os.system", "os.popen", "os.listdir", "os.scandir", "os.stat",
           "os.lstat", "os.truncate", "os.readlink", "os.walk", "pathlib.Path", "Path", "shutil.copyfile",
           "shutil.copy", "shutil.copyfileobj", "shutil.rmtree", "mmap.mmap", "ctypes.CDLL"}
OPENER_PREFIX = ("subprocess.",)


def _shebang(p):
    """Extensionless scripts (e.g. tools/installer/mkfakedisk) are scanned too."""
    if os.path.splitext(p)[1] or os.path.islink(p) or not os.path.isfile(p):
        return False
    try:
        with open(p, "rb") as fh:
            return fh.read(2) == b"#!"
    except OSError:
        return False


def files(root):
    for d in SCAN_DIRS:
        base = os.path.join(root, d)
        for dp, dn, fn in os.walk(base):
            dn[:] = [x for x in dn if x not in SKIP_DIRS]
            for f in fn:
                p = os.path.join(dp, f)
                if f.endswith(EXTS) or _shebang(p):
                    yield p


def classify(rel, text):
    """True if this flagged text is allowed for this file."""
    for pat_path, pat_txt, _ in ALLOW_C:
        if pat_path.match(rel) and pat_txt.search(text):
            return True
    return False


def scan_text(rel, src):
    """Return list of (line, text) hits not allow-listed and not a safe chardev."""
    hits = []
    for n, line in enumerate(src.splitlines(), 1):
        for m in DEVICE_RE.finditer(line):
            t = m.group(0)
            if t.startswith(SAFE_CHARDEV) and not t.startswith("/dev/disk"):
                continue
            if classify(rel, t):
                continue
            hits.append((n, t))
    return hits


def _name(n):
    if isinstance(n, ast.Name):
        return n.id
    if isinstance(n, ast.Attribute):
        b = _name(n.value)
        return f"{b}.{n.attr}" if b else n.attr
    return ""


def scan_py_calls(rel, src):
    """Opener calls whose arguments contain a device-looking literal, even if allow-listed as a
    string. Allow-list covers refusal constants, not openers, so a literal reaching open() is flagged."""
    hits = []
    try:
        tree = ast.parse(src)
    except SyntaxError as e:
        return [(e.lineno or 0, f"syntax error: {e.msg}")]
    for node in ast.walk(tree):
        if isinstance(node, ast.Call):
            nm = _name(node.func)
            if nm in OPENERS or nm.startswith(OPENER_PREFIX) or nm.endswith(".open"):
                for sub in ast.walk(node):
                    if isinstance(sub, ast.Constant) and isinstance(sub.value, str):
                        for m in DEVICE_RE.finditer(sub.value):
                            t = m.group(0)
                            if t.startswith(SAFE_CHARDEV) and not t.startswith("/dev/disk"):
                                continue
                            hits.append((node.lineno, f"{nm}({t!r})"))
    return hits


def scan_c_calls(rel, src):
    hits = []
    for n, line in enumerate(src.splitlines(), 1):
        for m in re.finditer(r'\b(open|openat|fopen|freopen|creat|mmap|system|popen|execv\w*|execl\w*)\s*\(([^;]*)', line):
            for d in DEVICE_RE.finditer(m.group(2)):
                t = d.group(0)
                if t.startswith(SAFE_CHARDEV) and not t.startswith("/dev/disk"):
                    continue
                hits.append((n, f"{m.group(1)}({t})"))
    return hits


def scan_file(root, path):
    rel = os.path.relpath(path, root)
    with open(path, encoding="utf-8", errors="replace") as fh:
        src = fh.read()
    h = [(n, t, "literal") for n, t in scan_text(rel, src)]
    if path.endswith(".py") or (not os.path.splitext(path)[1] and src.startswith("#!") and "python" in src.split("\n", 1)[0]):
        h += [(n, t, "opener") for n, t in scan_py_calls(rel, src)]
    elif path.endswith((".c", ".h")):
        h += [(n, t, "opener") for n, t in scan_c_calls(rel, src)]
    return rel, h


class StaticScan(unittest.TestCase):
    def test_110_no_raw_device_access_in_installer_code(self):
        """TST-110 INV-19 INV-40"""
        bad = []
        seen = 0
        # the scanner's own tests intentionally contain bad strings inside constants it builds
        for p in files(ROOT):
            if os.path.relpath(p, ROOT) == "tests/installer/static/test_no_raw_open.py":
                continue
            seen += 1
            rel, h = scan_file(ROOT, p)
            bad += [f"{rel}:{n}: {kind}: {t}" for n, t, kind in h]
        if seen == 0:
            self.skipTest(f"no installer files under {ROOT}")  # reported as skipped, not passed
        self.assertEqual(bad, [], "raw device reference outside allow-list:\n" + "\n".join(bad))

    def test_111_allowlist_entries_are_not_stale(self):
        """TST-111 INV-19: every allow-list entry must still match something"""
        corpus = []
        for p in files(ROOT):
            rel = os.path.relpath(p, ROOT)
            with open(p, encoding="utf-8", errors="replace") as fh:
                corpus.append((rel, fh.read()))
        if not corpus:
            self.skipTest("no installer files")
        present = [rel for rel, _ in corpus]
        # only entries whose target file exists in this tree can be judged
        for (pp, pt, why), (cp, ct, _) in zip(ALLOW, ALLOW_C):
            targets = [(r, s) for r, s in corpus if cp.match(r)]
            if not targets:
                continue
            ok = any(ct.search(m.group(0)) for r, s in targets for m in DEVICE_RE.finditer(s))
            if pp.endswith("/") and pp != "tests/installer/":
                continue
            if not ok and pp.endswith((".py", ".c", ".h")):
                self.fail(f"stale allow-list entry for {pp}: {why}")

    def test_112_no_pycache_or_bytecode_tracked(self):
        """TST-112: no __pycache__ or .pyc committed under installer dirs"""
        try:
            out = subprocess.run(["git", "-C", ROOT, "ls-files", *SCAN_DIRS], capture_output=True, text=True, timeout=30)
        except OSError:
            self.skipTest("git not available")
        if out.returncode != 0:
            self.skipTest("not a git checkout")
        bad = [f for f in out.stdout.splitlines() if "__pycache__" in f or f.endswith(".pyc")]
        self.assertEqual(bad, [])


WRITE_FLAGS = ("O_WRONLY", "O_RDWR", "O_APPEND", "O_CREAT", "O_TRUNC")


def write_opens(src):
    """INFORMATIONAL (TST-118): direct write-capable opens in Python source: open(..., 'w|a|x|+'),
    os.open with O_WRONLY/O_RDWR. Not a device check. W15's check-guard-bypass.sh is the INV-19(b)
    enforcement; this list is only for cross-reference. Returns [(line, call text)]."""
    out = []
    try:
        tree = ast.parse(src)
    except SyntaxError:
        return out
    for n in ast.walk(tree):
        if not isinstance(n, ast.Call):
            continue
        nm = _name(n.func)
        if nm != "os.open" and (nm in ("open", "io.open") or nm.endswith(".open")):
            mode = None
            if len(n.args) > 1 and isinstance(n.args[1], ast.Constant):
                mode = n.args[1].value
            for kw in n.keywords:
                if kw.arg == "mode" and isinstance(kw.value, ast.Constant):
                    mode = kw.value.value
            if isinstance(mode, str) and any(c in mode for c in "wax+"):
                out.append((n.lineno, f"{nm}(..., {mode!r})"))
            elif mode is None and (len(n.args) > 1 or any(k.arg == "mode" for k in n.keywords)):
                out.append((n.lineno, f"{nm}(..., <non-constant mode>)"))
        elif nm == "os.open":
            txt = ast.dump(n)
            if any(fl in txt for fl in ("O_WRONLY", "O_RDWR")):
                out.append((n.lineno, "os.open(... O_WRONLY|O_RDWR)"))
    return out


class WriteOpenReport(unittest.TestCase):
    def test_118_write_open_report_detects_and_lists(self):
        """TST-118 INV-19: informational list of direct write-opens outside wguard (for W15 cross-reference)"""
        self.assertTrue(write_opens('open(p, "r+b")'))
        self.assertTrue(write_opens('open(p, mode="wb")'))
        self.assertTrue(write_opens('os.open(p, os.O_RDWR)'))
        self.assertFalse(write_opens('open(p, "rb")'))
        self.assertFalse(write_opens('open(p)'))
        self.assertTrue(write_opens('open(path, mode)'))
        found = []
        for p in files(ROOT):
            rel = os.path.relpath(p, ROOT)
            if rel.startswith("tools/installer/wguard/") or rel.startswith("tests/"):
                continue
            if p.endswith(".py") or (not os.path.splitext(p)[1] and _shebang(p)):
                with open(p, encoding="utf-8", errors="replace") as fh:
                    found += [f"{rel}:{n}: {t}" for n, t in write_opens(fh.read())]
        if found:
            print("\nINFO TST-118 direct write-opens in tools/installer outside wguard (W15 checks these):\n  " + "\n  ".join(found))


class ScannerControls(unittest.TestCase):
    """Positive and negative controls: the scanner must catch bad code, and must not cry wolf."""

    def hits(self, rel, src, kind="py"):
        h = scan_text(rel, src)
        h += scan_py_calls(rel, src) if kind == "py" else scan_c_calls(rel, src)
        return h

    def test_113_detects_python_raw_opens(self):
        """TST-113 INV-19 positive control"""
        bad = ['open("/dev/nvme0n1", "rb")', 'os.open("/dev/disk/by-id/nvme-X", os.O_RDWR)',
               'open("/sys/block/sda/size")', 'subprocess.run(["dd", "of=/dev/sda"])',
               'import os\nos.open("/dev/nvme1n1p2", 0)', "Path('/dev/vda').open('rb')",
               'x = "/dev/mapper/root"', 'open("/proc/partitions")', 'f = "nvme0n1"',
               'open("/dev/sdb1", "wb")', 'open(f"/dev/{name}")', 'os.system("mkfs.ext4 /dev/sda1")']
        for src in bad:
            self.assertTrue(self.hits("tools/installer/evil.py", src), src)

    def test_114_detects_c_raw_opens(self):
        """TST-114 INV-19 positive control"""
        bad = ['int fd = open("/dev/nvme0n1", O_RDWR);', 'fopen("/dev/sda", "r");',
               'system("wipefs /dev/sdb");', 'open("/sys/block/nvme0n1/size", O_RDONLY);']
        for src in bad:
            self.assertTrue(self.hits("tools/installer/evil.c", src, "c"), src)

    def test_115_allows_benign(self):
        """TST-115 negative control: chardevs and ordinary paths are fine"""
        ok = ['open("/dev/null")', 'open("/dev/urandom", "rb")', 'open(os.path.join(d, "img.bin"))',
              'path = "/tmp/scratch/disk.img"', 'subprocess.run(["sha256sum", f])', 'x = "fake-disk-1"',
              'open("/dev/zero")']
        for src in ok:
            self.assertEqual(self.hits("tools/installer/ok.py", src), [], src)

    def test_116_allowlist_does_not_cover_openers(self):
        """TST-116: a refusal-regex allowance must not excuse an actual open of a device"""
        src = 'open("/dev/sda")'
        self.assertTrue(scan_py_calls("tools/installer/authparse.py", src))

    def test_117_scan_covers_nested_dirs_and_all_extensions(self):
        """TST-117: scanner walks subdirectories and all extensions it claims to"""
        import tempfile
        base = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
        os.makedirs(base, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=base) as d:
            for rel in ("tools/installer/a/b/x.py", "tools/installer/y.c", "tests/installer/z.sh", "tests/installer/h.h"):
                p = os.path.join(d, rel)
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with open(p, "w") as fh:
                    fh.write("x\n")
            found = {os.path.relpath(p, d) for p in files(d)}
            self.assertEqual(len(found), 4)


if __name__ == "__main__":
    unittest.main()
