# SPDX-License-Identifier: MIT
"""Trap harness for the mkimage adversarial tests. Runs a python mkimage in-process with
os.stat/lstat/fstat faked for one path and every open of that path (and of anything under
/dev) intercepted: recorded, then REFUSED with a marker exception, never performed, except
in swap mode where the open is real but the target is a scratch-only symlink swap.
Prints one line "TRAP-RESULT {json}" on stderr. No real device is ever opened."""
import builtins, json, os, runpy, stat, sys

spec = json.loads(sys.argv[1])
target = os.path.abspath(spec["target"]) if spec.get("target") else None
FAKE = {"blk": stat.S_IFBLK, "chr": stat.S_IFCHR, "fifo": stat.S_IFIFO, "sock": stat.S_IFSOCK,
        "lnk": stat.S_IFLNK, "dir": stat.S_IFDIR}
opens, stats = [], [0]
real_stat, real_lstat, real_fstat = os.stat, os.lstat, os.fstat
real_open, real_bopen = os.open, builtins.open


class TrapOpen(Exception):
    pass


_busy = [False]


def is_target(p):
    if _busy[0]:
        return False
    _busy[0] = True
    try:
        return _is_target(p)
    finally:
        _busy[0] = False


def _is_target(p):
    try:
        p = os.fspath(p)
        p = p.decode() if isinstance(p, bytes) else p
    except TypeError:
        return False                      # an fd number
    ap = os.path.abspath(p)
    rp = os.path.realpath(ap)
    return (target is not None and ap == target) or ap.startswith("/dev/") or rp.startswith("/dev/") or rp == "/dev"


def faked(res):
    if spec.get("fake_stat"):
        l = list(res)
        l[0] = FAKE[spec["fake_stat"]] | 0o600
        return os.stat_result(l)
    return res


def maybe_swap():
    n = spec.get("swap_after")
    if n is not None and stats[0] == n + 1:
        try:
            os.unlink(target)
        except FileNotFoundError:
            pass
        os.symlink(spec["swap_to"], target)


def st(real):
    def f(p, *a, **k):
        if not isinstance(p, int) and is_target(p):
            stats[0] += 1
            maybe_swap()
            if spec.get("fake_stat"):
                try:
                    r = real(p, *a, **k)
                except OSError:
                    r = real_stat(os.path.dirname(target))
                return faked(r)
        return real(p, *a, **k)
    return f


def fst(fd, *a, **k):
    return real_fstat(fd, *a, **k)


def guarded_open(real):
    def f(p, *a, **k):
        if not isinstance(p, int) and is_target(p):
            q = os.fspath(p)
            opens.append(q.decode() if isinstance(q, bytes) else q)
            if spec.get("swap_after") is None:      # device simulation: never perform the open
                raise TrapOpen(p)
        return real(p, *a, **k)
    return f


os.stat, os.lstat, os.fstat = st(real_stat), st(real_lstat), fst
os.open, builtins.open = guarded_open(real_open), guarded_open(real_bopen)
rc = 0
try:
    sys.argv = [spec["tool"]] + spec["args"]
    runpy.run_path(spec["tool"], run_name="__main__")
except SystemExit as e:
    c = e.code
    rc = 0 if c is None else c if isinstance(c, int) else 1
    if not isinstance(c, (int, type(None))):
        sys.stderr.write(str(c) + "\n")
except TrapOpen:
    rc = 99
    sys.stderr.write("mkimage OPENED a faked device path\n")
except Exception:
    import traceback; traceback.print_exc()
    rc = 1
os.stat, os.lstat, os.fstat = real_stat, real_lstat, real_fstat
sys.stderr.write("TRAP-RESULT " + json.dumps(dict(rc=rc, opens=opens, stats=stats[0])) + "\n")
