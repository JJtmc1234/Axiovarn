#!/usr/bin/env python3
"""Run artifact directory layout for the Axiovarn boot test harness (T004, L08-W08).

Layout of one run dir ($AXV_RUN_DIR):
  serial.log     guest serial output (written by the runner)
  qemu.cmdline   the exact QEMU argv, one shell-quoted line
  stderr         QEMU/harness stderr
  meta.json      git commit, image sha256, host accel, versions, timestamps
`latest` symlink in the parent directory points at the newest run dir.

CLI:
  axv_artifacts.py new  [--base DIR] [--name N]      print a fresh run dir
  axv_artifacts.py init [--run-dir D]                prepare an existing dir (no `latest`)
  axv_artifacts.py meta --run-dir D [--image F] [--accel A] [--cmdline-file F]
  axv_artifacts.py link --run-dir D                  point `latest` at D
"""
import argparse
import datetime
import hashlib
import json
import os
import platform
import re
import shlex
import shutil
import subprocess
import sys

VERSION = 1
FILES = ("serial.log", "qemu.cmdline", "stderr", "meta.json")


def default_base():
    if os.environ.get("AXV_RUN_BASE"):
        return os.environ["AXV_RUN_BASE"]
    # agreed with L08: <repo>/build/test-runs (build/ must stay out of git)
    here = os.path.dirname(os.path.abspath(__file__))
    return os.path.join(here, "..", "..", "build", "test-runs")


def new_run_dir(base=None, name=None):
    """Create a unique run dir (mkdir is atomic, so parallel runs never collide)."""
    base = os.path.abspath(base or default_base())  # normalizes ../..
    os.makedirs(base, exist_ok=True)
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%S")
    if name:
        name = re.sub(r"[^A-Za-z0-9._-]", "_", name).lstrip(".") or "run"
    prefix = f"{stamp}-{name}" if name else stamp
    for i in range(1000):
        d = os.path.join(base, f"{prefix}-{os.getpid()}" + (f"-{i}" if i else ""))
        try:
            os.mkdir(d)
        except FileExistsError:
            continue
        for f in ("serial.log", "stderr"):
            open(os.path.join(d, f), "a").close()
        return d
    raise RuntimeError("cannot allocate run dir")


def init_run_dir(run_dir):
    """Prepare an existing run dir (e.g. one made by axv-test): placeholders only.
    Never touches `latest`; the creator of the dir owns that."""
    os.makedirs(run_dir, exist_ok=True)
    for f in ("serial.log", "stderr"):
        open(os.path.join(run_dir, f), "a").close()
    return run_dir


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def git_commit():
    try:
        here = os.path.dirname(os.path.abspath(__file__))
        c = subprocess.run(["git", "-C", here, "rev-parse", "HEAD"],
                           capture_output=True, text=True, check=True).stdout.strip()
        dirty = subprocess.run(["git", "-C", here, "status", "--porcelain"],
                               capture_output=True, text=True, check=True).stdout.strip()
        return c, bool(dirty)
    except Exception:
        return None, None


def host_accel():
    """Report what the host could use: kvm if /dev/kvm is usable, else tcg."""
    return "kvm" if os.access("/dev/kvm", os.R_OK | os.W_OK) else "tcg"


def qemu_version(binary="qemu-system-x86_64"):
    exe = shutil.which(binary)
    if not exe:
        return None
    try:
        out = subprocess.run([exe, "--version"], capture_output=True, text=True).stdout
        return out.splitlines()[0].strip() if out else None
    except OSError:
        return None


def write_cmdline(run_dir, argv):
    with open(os.path.join(run_dir, "qemu.cmdline"), "w") as f:
        f.write(" ".join(shlex.quote(a) for a in argv) + "\n")


def write_meta(run_dir, image=None, accel=None, extra=None):
    commit, dirty = git_commit()
    meta = {
        "version": VERSION,
        "run_dir": os.path.abspath(run_dir),
        "created_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "git_commit": commit,
        "git_dirty": dirty,
        "image": os.path.abspath(image) if image else None,
        "image_sha256": sha256_file(image) if image and os.path.isfile(image) else None,
        "host_accel": host_accel(),
        "accel": accel or host_accel(),
        "qemu_version": qemu_version(),
        "host": platform.node(),
        "kernel": platform.release(),
    }
    meta.update(extra or {})
    tmp = os.path.join(run_dir, "meta.json.tmp")
    with open(tmp, "w") as f:
        json.dump(meta, f, indent=2, sort_keys=True)
        f.write("\n")
    os.replace(tmp, os.path.join(run_dir, "meta.json"))
    return meta


def update_latest(run_dir):
    """Atomically repoint <base>/latest at run_dir (relative link)."""
    run_dir = os.path.abspath(run_dir)
    base, leaf = os.path.split(run_dir)
    link = os.path.join(base, "latest")
    tmp = f"{link}.{os.getpid()}.tmp"
    if os.path.lexists(tmp):
        os.unlink(tmp)
    os.symlink(leaf, tmp)
    os.replace(tmp, link)
    return link


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    n = sub.add_parser("new"); n.add_argument("--base"); n.add_argument("--name")
    rd = dict(default=os.environ.get("AXV_RUN_DIR"))  # axv-test exports AXV_RUN_DIR
    i = sub.add_parser("init"); i.add_argument("--run-dir", **rd)
    m = sub.add_parser("meta"); m.add_argument("--run-dir", **rd)
    m.add_argument("--image"); m.add_argument("--accel"); m.add_argument("--cmdline-file")
    lk = sub.add_parser("link"); lk.add_argument("--run-dir", **rd)
    a = p.parse_args(argv)
    if a.cmd != "new" and not a.run_dir:
        p.error("--run-dir or $AXV_RUN_DIR required")
    if a.cmd == "new":
        d = new_run_dir(a.base, a.name); update_latest(d); print(d)
    elif a.cmd == "init":
        print(init_run_dir(a.run_dir))
    elif a.cmd == "meta":
        if a.cmdline_file:
            shutil.copyfile(a.cmdline_file, os.path.join(a.run_dir, "qemu.cmdline"))
        write_meta(a.run_dir, a.image, a.accel)
    else:
        print(update_latest(a.run_dir))
    return 0


if __name__ == "__main__":
    sys.exit(main())
