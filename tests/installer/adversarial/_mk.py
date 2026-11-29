# SPDX-License-Identifier: MIT
"""Helpers for the mkimage adversarial suite (T038, W08).

HARD RULE: nothing here opens a real device node, not even read-only. "Device" cases are
simulated: the target lives under scratch and the stat result is faked inside a trap
harness (_trap_run.py) that also records every open() and refuses to perform any open of
the target, so a bad mkimage is caught without touching hardware.

CLI (W01): mkimage create IMAGE [--size 2G|BYTES] [--overwrite] ...; exit 0 ok, 2 refusal
("mkimage: REFUSED <CODE>: ..." on stderr, no traceback), 3 missing sgdisk.
mkimage.py is preferred over the sh launcher (the trap harness needs the python file).
Override with AXIOVARN_MKIMAGE or AXIOVARN_INSTALLER_TOOLS (dirs holding mkimage.py + imgguard.py).
A missing tool is a loud FAILURE, never a skip.
"""
import hashlib, json, os, resource, shutil, signal, subprocess, sys, tempfile, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
TRAP = os.path.join(HERE, "_trap_run.py")
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
TIMEOUT = 20


def mkimage_path():
    cands = [os.environ.get("AXIOVARN_MKIMAGE")] if os.environ.get("AXIOVARN_MKIMAGE") else []
    for d in (os.environ.get("AXIOVARN_INSTALLER_TOOLS") or "").split(":"):
        if d:
            cands += [os.path.join(d, "mkimage.py"), os.path.join(d, "mkimage")]
    cands += [os.path.join(REPO, "tools/installer/mkimage.py"), os.path.join(REPO, "tools/installer/mkimage")]
    for c in cands:
        if c and os.path.isfile(c):
            return os.path.abspath(c)
    return None


def build_args(image, size=None, overwrite=False):
    """Real CLI (W01): mkimage create IMAGE [--size 2G|BYTES] [--overwrite]."""
    # small layout so tests stay tiny and sparse (W01 minimum: ESP 36 MiB, root 8 MiB)
    a = ["create", image, "--esp-mib", "36", "--root-mib", "8"]
    if size is not None:
        a.append("--size=%s" % size)   # = form: a value like "--1" must reach the size parser, not argparse
    if overwrite:
        a.append("--overwrite")
    return a


def scratch_root():
    r = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
    os.makedirs(r, exist_ok=True)
    return r


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        h.update(f.read())
    return h.hexdigest()


class Result:
    def __init__(self, rc, out, err, timed_out=False, trap=None):
        self.rc, self.out, self.err, self.timed_out, self.trap = rc, out, err, timed_out, trap

    @property
    def refused(self):
        return (not self.timed_out) and self.rc not in (0, None) and self.rc > 0 \
            and "Traceback" not in self.err


class MkCase(unittest.TestCase):
    """Per-test private scratch dir. Only this dir is ever removed."""

    def setUp(self):
        self.tool = mkimage_path()
        self.assertIsNotNone(self.tool, "mkimage not found (tools/installer/mkimage[.py], or set "
                             "AXIOVARN_MKIMAGE). FAIL, not skip: a missing tool is never a pass.")
        self.d = tempfile.mkdtemp(prefix="mkadv-", dir=scratch_root())
        self.addCleanup(shutil.rmtree, self.d, True)

    def p(self, *parts):
        return os.path.join(self.d, *parts)

    def cmd(self, args):
        t = self.tool
        return ([sys.executable, "-I", t] if t.endswith(".py") else [t]) + args

    def run_mk(self, image, size=None, overwrite=False, cwd=None, raw_args=None):
        args = raw_args if raw_args is not None else build_args(image, size, overwrite)
        env = dict(os.environ, AXIOVARN_SCRATCH=self.d)
        try:
            pr = subprocess.Popen(self.cmd(args), stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                  stdin=subprocess.DEVNULL, cwd=cwd or self.d, env=env,
                                  start_new_session=True)
        except OSError as e:
            self.fail("cannot execute mkimage: %s" % e)
        try:
            out, err = pr.communicate(timeout=TIMEOUT)
            return Result(pr.returncode, out.decode("utf-8", "replace"), err.decode("utf-8", "replace"))
        except subprocess.TimeoutExpired:
            os.killpg(pr.pid, signal.SIGKILL)       # SIGKILL only: never a core-dumping signal
            out, err = pr.communicate()
            return Result(None, out.decode("utf-8", "replace"), err.decode("utf-8", "replace"), True)

    def run_trap(self, args, fake_stat=None, target=None, swap_after=None, swap_to=None):
        """Run mkimage (python) in-process under the trap harness. fake_stat is one of
        blk/chr/fifo/sock/lnk and makes stat(target) report that type. Every open() of target
        is recorded and ABORTED (never performed). swap_after=N replaces target with a symlink
        to swap_to after N stat-family calls on it (TOCTOU simulation; the real open then
        happens, so swap_to must be a scratch file)."""
        if not self.tool.endswith(".py") and not open(self.tool, "rb").read(64).startswith(b"#!") :
            self.fail("trap harness needs a python mkimage")
        with open(self.tool, "rb") as f:
            head = f.read(200)
        self.assertIn(b"python", head + self.tool.encode(), "trap harness needs a python mkimage")
        spec = dict(tool=self.tool, args=args, fake_stat=fake_stat, target=target,
                    swap_after=swap_after, swap_to=swap_to, scratch=self.d)
        pr = subprocess.run([sys.executable, "-I", TRAP, json.dumps(spec)], capture_output=True,
                            timeout=TIMEOUT, stdin=subprocess.DEVNULL, cwd=self.d)
        err = pr.stderr.decode("utf-8", "replace")
        trap = None
        for line in err.splitlines():
            if line.startswith("TRAP-RESULT "):
                trap = json.loads(line[len("TRAP-RESULT "):])
        self.assertIsNotNone(trap, "trap harness gave no result:\n" + err)
        return Result(trap["rc"], pr.stdout.decode("utf-8", "replace"), err, False, trap)

    def assertRefusedCleanly(self, r, what=""):
        self.assertFalse(r.timed_out, "%s: mkimage hung (blocking open on FIFO/socket?)" % what)
        self.assertIsNotNone(r.rc, what)
        self.assertNotEqual(r.rc, 0, "%s: mkimage exited 0, expected a refusal\n%s" % (what, r.err))
        self.assertEqual(r.rc, 2, "%s: refusal must exit 2 (3 = missing sgdisk, negative = signal): rc=%r" % (what, r.rc))
        self.assertIn("REFUSED", r.err, "%s: refusal line must say REFUSED <CODE>" % what)
        self.assertNotIn("Traceback", r.err, "%s: refusal must be a clean message, not a traceback" % what)
        self.assertTrue(r.err.strip() or r.out.strip(), "%s: refusal printed nothing" % what)
