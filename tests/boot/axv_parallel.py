#!/usr/bin/env python3
"""Parallel job runner for the Axiovarn boot test harness (T004, owner L08-W09).

Library:
    run_jobs(jobs, max_jobs, base_dir) -> list[JobResult]   (input order)
    make_run_dir(base_dir, name) -> Path                     (unique, race free)
    parse_jobs(value) -> int                                 ("4", "auto")

Each Job is {name, argv, env (optional)}. argv items may contain '{run_dir}'.
Timeouts are NOT handled here: wrap the command with supervised() (supervise.py). Every job gets its
own run directory and the environment variables AXV_RUN_DIR and AXV_SERIAL_LOG
(<run dir>/serial.log). Nothing is shared between jobs: no common files, no
global counters; the only shared object is the thread pool's semaphore.
This module never opens or writes anything outside base_dir.

CLI (for experiments / the entry point may import the library instead):
    axv_parallel.py -j N --run-base DIR -- <cmd...>  [--name X]   (repeat via --repeat K)
"""
import argparse
import dataclasses
import json
import os
import re
import secrets
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

MAX_AUTO = 4  # auto cap: each guest wants RAM and a core; be conservative


def parse_jobs(value, cpus=None):
    """'auto' or '0' -> min(cpus, MAX_AUTO); otherwise a positive int."""
    cpus = cpus or os.cpu_count() or 1
    s = str(value).strip().lower()
    if s in ("auto", "0"):
        return max(1, min(cpus, MAX_AUTO))
    n = int(s)
    if n < 1:
        raise ValueError("-j must be >= 1 (or 0/auto)")
    return n


def _safe(name):
    return re.sub(r"[^A-Za-z0-9._-]", "_", name)[:64] or "job"


def make_run_dir(base_dir, name):
    """Create a unique run dir. mkdir is atomic, so concurrent callers (even from
    separate processes) can never get the same directory."""
    base = Path(base_dir)
    base.mkdir(parents=True, exist_ok=True)
    stamp = time.strftime("%Y%m%dT%H%M%S")
    while True:
        d = base / f"{stamp}-{os.getpid()}-{secrets.token_hex(3)}-{_safe(name)}"
        try:
            d.mkdir()
            return d
        except FileExistsError:
            continue


@dataclasses.dataclass
class JobResult:
    name: str
    run_dir: str
    returncode: int  # -1 start failure; otherwise the job's exit code (supervise.py: 124 timeout)
    start: float
    end: float
    error: str = ""

    def to_dict(self):
        return dataclasses.asdict(self)


def _run_one(job, base_dir):
    run_dir = make_run_dir(base_dir, job["name"])
    env = dict(os.environ)
    env.update(job.get("env") or {})
    env["AXV_RUN_DIR"] = str(run_dir)
    env["AXV_SERIAL_LOG"] = str(run_dir / "serial.log")
    start = time.time()
    err = ""
    argv = [str(x).replace("{run_dir}", str(run_dir)) for x in job["argv"]]
    try:
        with open(run_dir / "stdout.log", "wb") as so, open(run_dir / "stderr.log", "wb") as se:
            rc = subprocess.run(argv, env=env, cwd=str(run_dir),
                                stdin=subprocess.DEVNULL, stdout=so, stderr=se).returncode
    except OSError as e:
        rc, err = -1, str(e)
    end = time.time()
    res = JobResult(job["name"], str(run_dir), rc, start, end, err)
    (run_dir / "job.json").write_text(json.dumps(res.to_dict()) + "\n")
    return res


SUPERVISE = Path(__file__).with_name("supervise.py")


def supervised(cmd, timeout):
    """argv that runs cmd under supervise.py (W03), which owns timeout and teardown.
    '{run_dir}' in an argv item is replaced with the job's run dir."""
    return [sys.executable, str(SUPERVISE), "--timeout", str(timeout),
            "--run-dir", "{run_dir}", "--"] + list(cmd)


def run_jobs(jobs, max_jobs, base_dir):
    """Run jobs with at most max_jobs at once. Results keep input order."""
    if max_jobs < 1:
        raise ValueError("max_jobs must be >= 1")
    with ThreadPoolExecutor(max_workers=max_jobs) as ex:
        futs = [ex.submit(_run_one, j, base_dir) for j in jobs]
        return [f.result() for f in futs]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("-j", "--jobs", default="auto")
    ap.add_argument("--run-base", required=True)
    ap.add_argument("--name", default="job")
    ap.add_argument("--repeat", type=int, default=1)
    ap.add_argument("--timeout", type=float, default=None, help="wrap in supervise.py")
    ap.add_argument("cmd", nargs=argparse.REMAINDER)
    a = ap.parse_args(argv)
    cmd = a.cmd[1:] if a.cmd[:1] == ["--"] else a.cmd
    if not cmd:
        ap.error("no command")
    if a.timeout is not None:
        cmd = supervised(cmd, a.timeout)
    jobs = [{"name": f"{a.name}{i}", "argv": cmd}
            for i in range(a.repeat)]
    res = run_jobs(jobs, parse_jobs(a.jobs), a.run_base)
    print(json.dumps([r.to_dict() for r in res], indent=1))
    return 0 if all(r.returncode == 0 for r in res) else 1


if __name__ == "__main__":
    sys.exit(main())
