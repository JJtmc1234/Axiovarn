#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""flake_matrix.py: boot-flake matrix runner (T037 part 1, owner L08-W07).

Runs an existing boot case through axv-test over a matrix of cells

    firmware (bios, uefi) x accel (kvm, tcg) x smp (1, 2, 4) x ram (256M, 512M, 1G)
    x irqchip (default, split; kvm only)

N times per cell, STRICTLY SEQUENTIALLY (one QEMU at a time, so timing is not
disturbed by our own load). For kvm cells the two irqchip variants are A/B
interleaved: per repeat both run back to back, and the order alternates
between repeats so neither always runs first.

Results: one JSON object per line (schema 1, see below) appended to
  ~/.cache/axiovarn/flake-matrix.<stamp>/results.jsonl
Run dirs of passing runs are deleted, failing ones are kept (their path is in
the record). A max-runs and a max-disk cap stop the matrix early.

JSONL schema 1 (agreed with L08-W09, who reads it in flake_report.py):
  {"schema":1,"type":"meta","stamp":..,"iso":..,"iso_sha256":..,"case":..,
   "timeout_s":..,"repeats":..,"git_commit":..,"host_accel":[..]}
  {"schema":1,"type":"run","seq":int,"ts":"UTC ISO8601","case":name,
   "cell":{"firmware","accel","smp":int,"ram","irqchip":"default|split"},
   "repeat":int (1-based),"outcome":"pass|fail|timeout|crash|harness_error",
   "rc":int (axv-test exit code),"elapsed_s":float,"note":str,
   "suspected_firmware_hang":bool,"run_dir":path|null (null = deleted, it passed)}
  {"schema":1,"type":"end","runs":int,"stopped":"done|max_runs|max_disk|interrupted"}
irqchip is always "default" for tcg cells (the flag only exists for kvm).

Environment: AXV_ISO (the boot-test ISO, or --iso), AXV_RUN_SH / AXV_SUPERVISE
are honoured by axv-test (that is how the tests use a fake guest runner).
No physical disk is touched (the ISO is only read), no /tmp is used, QEMU runs
-display none via run.sh, children are killed with SIGTERM/SIGKILL only (never
a core-dumping signal) and core files are disabled with RLIMIT_CORE=0.
"""
import argparse
import datetime
import hashlib
import itertools
import json
import os
import re
import resource
import shutil
import signal
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SCHEMA = 1
ALL_FIRMWARE = ("bios", "uefi")
ALL_ACCEL = ("kvm", "tcg")
ALL_SMP = (1, 2, 4)
ALL_RAM = ("256M", "512M", "1G")
ALL_IRQCHIP = ("default", "split")
DEFAULT_CASE = os.path.join(HERE, "cases", "boot-smoke.case")
OVERRIDE_KEYS = ("name", "firmware", "accel", "memory", "smp", "timeout")


def default_root():
    return os.path.join(os.environ.get("XDG_CACHE_HOME") or os.path.expanduser("~/.cache"),
                        "axiovarn")


def parse_size(text):
    m = re.fullmatch(r"(\d+(?:\.\d+)?)\s*([KMGT]?)B?", text.strip(), re.I)
    if not m:
        raise argparse.ArgumentTypeError("bad size %r (use e.g. 2G, 500M)" % text)
    mult = {"": 1, "K": 1 << 10, "M": 1 << 20, "G": 1 << 30, "T": 1 << 40}[m.group(2).upper()]
    return int(float(m.group(1)) * mult)


def csv_choice(allowed, conv=str):
    def parse(text):
        vals = [conv(v) for v in text.split(",") if v]
        bad = [v for v in vals if v not in allowed]
        if bad or not vals:
            raise argparse.ArgumentTypeError("%r not in %s" % (bad or text, ",".join(map(str, allowed))))
        return vals
    return parse


def kvm_usable():
    return os.access("/dev/kvm", os.R_OK | os.W_OK)


def build_plan(firmware, accel, smp, ram, irqchip, repeats):
    """Ordered list of runs. Base cells (fw, accel, smp, ram) in a fixed order; per
    base cell, per repeat, the kvm irqchip variants run adjacent and alternate order."""
    plan = []
    for fw, ac, sm, rm in itertools.product(firmware, accel, smp, ram):
        variants = [v for v in ALL_IRQCHIP if v in irqchip] if ac == "kvm" else ["default"]
        if ac == "kvm" and not variants:
            continue  # irqchip subset excludes everything for kvm
        for rep in range(1, repeats + 1):
            order = variants if rep % 2 == 1 else list(reversed(variants))
            for irq in order:
                plan.append({"firmware": fw, "accel": ac, "smp": sm, "ram": rm,
                             "irqchip": irq, "repeat": rep})
    return plan


def cell_of(item):
    return {k: item[k] for k in ("firmware", "accel", "smp", "ram", "irqchip")}


def cell_slug(item):
    return "%s-%s-smp%d-%s-%s-r%d" % (item["firmware"], item["accel"], item["smp"],
                                      item["ram"], item["irqchip"], item["repeat"])


def derive_case(base_text, item, timeout, name):
    """Copy of the base case with the matrix keys replaced (other lines verbatim)."""
    repl = {"name": name, "firmware": item["firmware"], "accel": item["accel"],
            "memory": item["ram"], "smp": str(item["smp"])}
    if timeout:
        repl["timeout"] = str(timeout)
    out, seen = [], set()
    for line in base_text.splitlines():
        m = re.match(r"\s*([A-Za-z_]+)\s*=", line)
        if m and m.group(1) in repl:
            if m.group(1) in seen:
                continue
            out.append("%s=%s" % (m.group(1), repl[m.group(1)]))
            seen.add(m.group(1))
        else:
            out.append(line)
    out += ["%s=%s" % (k, v) for k, v in repl.items() if k not in seen]
    return "\n".join(out) + "\n"


def dir_size(path):
    total = 0
    for root, _dirs, files in os.walk(path):
        for f in files:
            try:
                total += os.lstat(os.path.join(root, f)).st_size
            except OSError:
                pass
    return total


def _no_core():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


class Child:
    """The one running axv-test; killed with SIGTERM then SIGKILL (never a core-dumping signal)."""
    current = None

    @classmethod
    def kill(cls):
        p = cls.current
        if p is None or p.poll() is not None:
            return
        for sig, wait in ((signal.SIGTERM, 8), (signal.SIGKILL, 8)):
            try:
                os.killpg(p.pid, sig)
            except ProcessLookupError:
                return
            try:
                p.wait(wait)
                return
            except subprocess.TimeoutExpired:
                continue


class Interrupted(Exception):
    pass


def run_axv_test(case_file, run_base, env):
    cmd = [sys.executable, os.path.join(HERE, "axv-test"), "--json", "--run-dir", run_base, case_file]
    p = subprocess.Popen(cmd, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE, text=True, start_new_session=True,
                         preexec_fn=_no_core)
    Child.current = p
    try:
        out, err = p.communicate()
    except BaseException:
        Child.kill()
        raise
    finally:
        Child.current = None
    return p.returncode, out, err


def parse_case_result(rc, out, err):
    """-> (outcome, note, elapsed, run_dir, suspected)"""
    try:
        c = json.loads(out)["cases"][0]
    except (ValueError, KeyError, IndexError, TypeError):
        return "harness_error", "no JSON from axv-test: %s" % (err.strip()[-200:] or "empty"), 0.0, None, False
    note = c.get("note") or ""
    suspected = note.startswith("suspected_firmware_hang")
    outcome = c.get("outcome", "harness_error")
    if outcome == "harness_error" and c.get("reason"):
        note = (note + " " + c["reason"]).strip()
    return outcome, note, float(c.get("duration_s") or 0.0), c.get("run_dir") or None, suspected


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def git_commit():
    try:
        return subprocess.run(["git", "-C", HERE, "rev-parse", "--short", "HEAD"], capture_output=True,
                              text=True, timeout=10).stdout.strip() or "unknown"
    except (OSError, subprocess.SubprocessError):
        return "unknown"


def utcnow():
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def print_plan(plan, args, kvm_skipped):
    cells = {tuple(cell_of(i).values()) for i in plan}
    print("flake-matrix plan: %d runs = %d cells x up to %d repeats (strictly sequential)"
          % (len(plan), len(cells), args.repeats))
    print("  firmware=%s accel=%s smp=%s ram=%s irqchip=%s" % tuple(
        ",".join(map(str, v)) for v in (args.firmware, args.accel, args.smp, args.ram, args.irqchip)))
    print("  caps: max-runs=%d max-disk=%d bytes; case=%s" % (args.max_runs, args.max_disk, args.case))
    if kvm_skipped:
        print("  NOTE: /dev/kvm is not usable here, kvm cells are excluded")
    if len(plan) > args.max_runs:
        print("  NOTE: plan exceeds max-runs, the first %d runs will execute" % args.max_runs)
    for i, item in enumerate(plan[: args.show], 1):
        print("  %4d  %s" % (i, cell_slug(item)))
    if len(plan) > args.show:
        print("  ... %d more" % (len(plan) - args.show))


def parse_args(argv):
    ap = argparse.ArgumentParser(description="Boot flake matrix (sequential, A/B interleaved).")
    ap.add_argument("--firmware", type=csv_choice(ALL_FIRMWARE), default=list(ALL_FIRMWARE))
    ap.add_argument("--accel", type=csv_choice(ALL_ACCEL), default=list(ALL_ACCEL))
    ap.add_argument("--smp", type=csv_choice(ALL_SMP, int), default=list(ALL_SMP))
    ap.add_argument("--ram", type=csv_choice(ALL_RAM), default=list(ALL_RAM))
    ap.add_argument("--irqchip", type=csv_choice(ALL_IRQCHIP), default=list(ALL_IRQCHIP),
                    help="kvm only; tcg cells always run once per repeat")
    ap.add_argument("--repeats", "-n", type=int, default=5, help="runs per cell (default 5)")
    ap.add_argument("--case", default=DEFAULT_CASE, help="base .case file (default cases/boot-smoke.case)")
    ap.add_argument("--iso", default=None, help="test ISO (default $AXV_ISO)")
    ap.add_argument("--timeout", type=int, default=None, help="per-run timeout override, seconds")
    ap.add_argument("--max-runs", type=int, default=500)
    ap.add_argument("--max-disk", type=parse_size, default=parse_size("2G"))
    ap.add_argument("--out", default=None, help="results dir (default ~/.cache/axiovarn/flake-matrix.<stamp>)")
    ap.add_argument("--dry-run", action="store_true", help="print the plan and exit")
    ap.add_argument("--show", type=int, default=40, help="plan lines printed by --dry-run")
    ap.add_argument("--allow-no-kvm", action="store_true", help=argparse.SUPPRESS)  # tests
    a = ap.parse_args(argv)
    if a.repeats < 1 or a.max_runs < 1:
        ap.error("--repeats and --max-runs must be >= 1")
    return a


def main(argv=None):
    args = parse_args(sys.argv[1:] if argv is None else argv)
    kvm_skipped = False
    accel = list(args.accel)
    if "kvm" in accel and not kvm_usable() and not args.allow_no_kvm:
        accel.remove("kvm")
        kvm_skipped = True
    plan = build_plan(args.firmware, accel, args.smp, args.ram, args.irqchip, args.repeats)
    if args.dry_run:
        print_plan(plan, args, kvm_skipped)
        return 0
    if not plan:
        print("flake-matrix: empty plan", file=sys.stderr)
        return 2
    iso = args.iso or os.environ.get("AXV_ISO")
    if not iso or not os.path.isfile(iso):
        print("flake-matrix: need the test ISO: set AXV_ISO or --iso (make test-iso builds it)", file=sys.stderr)
        return 2
    iso = os.path.abspath(iso)
    if iso.startswith("/dev/") or not os.path.isfile(args.case):
        print("flake-matrix: bad ISO or case path", file=sys.stderr)
        return 2
    with open(args.case) as f:
        base_text = f.read()
    case_name = "flake"
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    out_dir = os.path.abspath(args.out or os.path.join(default_root(), "flake-matrix." + stamp))
    if out_dir.startswith("/tmp/") or out_dir.startswith("/dev/"):
        print("flake-matrix: refusing %s (no /tmp, no /dev)" % out_dir, file=sys.stderr)
        return 2
    os.makedirs(out_dir, exist_ok=True)
    runs_dir = os.path.join(out_dir, "runs")
    os.makedirs(runs_dir, exist_ok=True)
    results = open(os.path.join(out_dir, "results.jsonl"), "a", buffering=1)

    def emit(obj):
        results.write(json.dumps(obj, sort_keys=False) + "\n")
        results.flush()

    emit({"schema": SCHEMA, "type": "meta", "stamp": stamp, "iso": iso, "iso_sha256": sha256(iso),
          "case": os.path.basename(args.case), "timeout_s": args.timeout, "repeats": args.repeats,
          "git_commit": git_commit(), "host_accel": (["kvm"] if kvm_usable() else []) + ["tcg"]})
    print("flake-matrix: %d planned runs, results in %s" % (len(plan), out_dir), file=sys.stderr)

    state = {"stopped": "done"}

    def on_signal(signum, _frame):
        raise Interrupted(signum)

    signal.signal(signal.SIGINT, on_signal)
    signal.signal(signal.SIGTERM, on_signal)

    seq = 0
    done = 0
    kept_bytes = 0
    try:
        for item in plan:
            if done >= args.max_runs:
                state["stopped"] = "max_runs"
                break
            if kept_bytes >= args.max_disk:
                state["stopped"] = "max_disk"
                break
            seq += 1
            slug = cell_slug(item)
            cell_dir = os.path.join(runs_dir, "%04d-%s" % (seq, slug))
            os.makedirs(cell_dir, exist_ok=True)
            case_file = os.path.join(cell_dir, "flake.case")
            with open(case_file, "w") as f:
                f.write(derive_case(base_text, item, args.timeout, case_name))
            env = dict(os.environ, AXV_ISO=iso)
            env.pop("AXV_IRQCHIP", None)
            if item["accel"] == "kvm":
                env["AXV_IRQCHIP"] = item["irqchip"]
            rc, out, err = run_axv_test(case_file, os.path.join(cell_dir, "run"), env)
            outcome, note, elapsed, run_dir, suspected = parse_case_result(rc, out, err)
            kept = None
            if outcome == "pass" and rc == 0:
                shutil.rmtree(cell_dir, ignore_errors=True)
            else:
                kept = run_dir or cell_dir
                kept_bytes += dir_size(cell_dir)
            emit({"schema": SCHEMA, "type": "run", "seq": seq, "ts": utcnow(), "case": case_name,
                  "cell": cell_of(item), "repeat": item["repeat"], "outcome": outcome, "rc": rc,
                  "elapsed_s": round(elapsed, 2), "note": note,
                  "suspected_firmware_hang": suspected, "run_dir": kept})
            done += 1
            print("%4d/%d %-44s %-13s rc=%d %.1fs%s" % (seq, min(len(plan), args.max_runs), slug,
                  outcome, rc, elapsed, "  " + note if note else ""), file=sys.stderr)
    except Interrupted:
        Child.kill()
        state["stopped"] = "interrupted"
    finally:
        emit({"schema": SCHEMA, "type": "end", "runs": done, "stopped": state["stopped"]})
        results.close()
    print("flake-matrix: %d runs, stopped=%s, %s" % (done, state["stopped"], os.path.join(out_dir, "results.jsonl")),
          file=sys.stderr)
    return 130 if state["stopped"] == "interrupted" else 0


if __name__ == "__main__":
    sys.exit(main())
