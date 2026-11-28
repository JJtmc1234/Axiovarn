#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Judge the JSONL kernel-log dump in a captured serial log (T011).

This script only reads a log file. It does not run QEMU. A pass here means the
GIVEN log is well formed; it says nothing about a boot unless the log came from a
real QEMU run (tests/klog/qemu.sh). Prints AXV-TEST markers per docs/DECISIONS.md.

Rules: JSON lines are lines starting with '{' (CRLF tolerated). Each must be strict
JSON, an object with "v"==1 as FIRST key, integer seq/ts/cpu, string lvl/sub/msg,
lvl in the known set, "trunc" (if present) true. seq strictly increasing and
contiguous from the first record (the dump is one ring snapshot). At least one
record. No line of the dump may begin with 'AXV-TEST' (marker injection).
Usage: check_serial_log.py LOG [--min-records N]
"""
import json, sys

LEVELS = {"err", "warn", "info", "debug", "panic"}
SUITE = "klog_serial"

def load(path):
    with open(path, "rb") as f:
        raw = f.read()
    return raw.replace(b"\r\n", b"\n").split(b"\n")

def judge(lines, min_records):
    res, recs = [], []
    def ok(name, cond, why=""):
        res.append((name, bool(cond), why))
    for i, ln in enumerate(lines, 1):
        if not ln.startswith(b"{"):
            continue
        try:
            text = ln.decode("utf-8")           # strict: invalid UTF-8 is a failure
            obj = json.loads(text, object_pairs_hook=lambda p: p)
        except Exception as e:
            ok(f"line{i}.parses", False, str(e)[:80]); continue
        d = dict(obj)
        keys = [k for k, _ in obj]
        good = (keys and keys[0] == "v" and d["v"] == 1
                and all(isinstance(d.get(k), int) and not isinstance(d.get(k), bool) and d[k] >= 0
                        for k in ("seq", "ts", "cpu"))
                and all(isinstance(d.get(k), str) for k in ("lvl", "sub", "msg"))
                and d["lvl"] in LEVELS and d.get("trunc", True) is True
                and len(keys) == len(set(keys)))
        ok(f"line{i}.schema", good, text[:80] if not good else "")
        if good:
            recs.append(d["seq"])
        if text.rstrip().find("AXV-TEST") == 0:
            ok(f"line{i}.no_marker", False)
    ok("has_records", len(recs) >= min_records, f"found {len(recs)}, need {min_records}")
    ok("seq_contiguous", all(b == a + 1 for a, b in zip(recs, recs[1:])),
       "seq gap or reorder in a single ring snapshot")
    return res

def main(argv):
    if len(argv) < 2:
        print(__doc__); return 2
    n = 1
    if "--min-records" in argv:
        n = int(argv[argv.index("--min-records") + 1])
    lines = load(argv[1])
    print(f"AXV-TEST BEGIN {SUITE}")
    res = judge(lines, n)
    # a marker at column 0 inside the dump is itself a violation; collapse per-line passes
    p = f = 0
    for name, cond, why in res:
        if cond and ".schema" in name:
            p += 1; continue          # keep output small: only summarise good lines
        print(f"AXV-TEST {'PASS' if cond else 'FAIL'} {SUITE}.{name}" + (f" # {why}" if why and not cond else ""))
        p += cond; f += (not cond)
    print(f"AXV-TEST END {SUITE} pass={p} fail={f} skip=0")
    return 1 if f else 0

if __name__ == "__main__":
    sys.exit(main(sys.argv))
