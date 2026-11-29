#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run the tests/boot unit tests with every temporary file in a private directory.

/tmp is RAM-backed on Mother and the project rule is never to fill it. This runner makes
one private directory ${XDG_CACHE_HOME:-~/.cache}/axiovarn/unit-tmp.XXXXXX, points
tempfile.tempdir and TMPDIR at it (so subprocesses inherit it) BEFORE the tests are
imported, runs the same two `unittest discover` calls the Makefile `unit` target used to
run, and removes exactly that directory on the way out (normal exit, failure, exception,
SIGTERM or SIGINT). It never shells out to rm and never deletes anything else.

Usage: run_unit.py   (run from tests/boot; `make unit` does that)
Exit status: 0 all tests passed, 1 a test failed or errored, 143/130 on SIGTERM/SIGINT.
"""
import os
import shutil
import signal
import stat
import sys
import tempfile
import unittest

PREFIX = "unit-tmp."


def cache_base():
    root = os.environ.get("XDG_CACHE_HOME") or os.path.join(os.path.expanduser("~"), ".cache")
    return os.path.join(root, "axiovarn")


def make_private_dir():
    base = cache_base()
    os.makedirs(base, exist_ok=True)
    return tempfile.mkdtemp(prefix=PREFIX, dir=base)  # 0700, random suffix


def _make_writable(func, path, _excinfo):
    """rmtree onerror: a test may leave a read-only dir behind; make it removable and retry."""
    try:
        os.chmod(os.path.dirname(path), stat.S_IRWXU)
        os.chmod(path, stat.S_IRWXU)
        func(path)
    except OSError:
        pass


def remove_private_dir(path):
    """Delete `path` only if it is one of our unit-tmp.* dirs directly under the cache base."""
    real = os.path.realpath(path)
    base = os.path.realpath(cache_base())
    if os.path.dirname(real) != base or not os.path.basename(real).startswith(PREFIX):
        sys.stderr.write("run_unit: refusing to remove %r (not a %s* dir under %s)\n"
                         % (path, PREFIX, base))
        return False
    shutil.rmtree(real, onerror=_make_writable)
    return not os.path.exists(real)


_GOT = []


def _on_signal(signum, _frame):
    # KeyboardInterrupt (unlike SystemExit) is not swallowed by unittest's per-test handling,
    # so it unwinds through the runner into main()'s finally block.
    _GOT.append(signum)
    raise KeyboardInterrupt


def run_discover(start, top=None):
    suite = unittest.TestLoader().discover(start_dir=start, pattern="test_*.py", top_level_dir=top)
    return unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful()


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    os.chdir(here)
    sys.path.insert(0, here)
    tmp = make_private_dir()
    old = {s: signal.signal(s, _on_signal) for s in (signal.SIGTERM, signal.SIGINT)}
    old_tempdir, old_env = tempfile.tempdir, os.environ.get("TMPDIR")
    ok = False
    try:
        tempfile.tempdir = tmp
        os.environ["TMPDIR"] = tmp
        print("run_unit: private temp dir %s" % tmp, flush=True)
        ok = run_discover(".")
        if ok and os.path.isdir("tests"):
            ok = run_discover("tests", top=".")
    except KeyboardInterrupt:
        ok = False
    finally:
        tempfile.tempdir = old_tempdir
        if old_env is None:
            os.environ.pop("TMPDIR", None)
        else:
            os.environ["TMPDIR"] = old_env
        for s, h in old.items():
            signal.signal(s, h)
        gone = remove_private_dir(tmp)
        print("run_unit: removed %s" % tmp if gone else "run_unit: WARNING could not remove %s" % tmp,
              flush=True)
    if _GOT:
        return 128 + _GOT[0]
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
