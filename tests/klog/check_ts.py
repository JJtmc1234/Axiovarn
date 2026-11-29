#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Judge the "ts" field of klog JSONL in a serial capture (T011 clock wiring, docs/klog-clock-wiring.md).

Reads a log file and never runs QEMU. A pass means the GIVEN capture meets all of:
  count     at least --min-records JSON records ('{' lines, console noise is ignored)
  nonzero   every ts > 0 (ts 0 means "no clock wired", see the doc)
  monotone  ts never decreases in seq order (equal values are allowed)
  advances  the last ts is greater than the first (a constant ts is not a clock)
ts is NOT wall time: before the TSC is calibrated it is a synthetic counter (see the doc), so
this script checks ordering and presence only, never magnitude.
Usage: check_ts.py LOG [--min-records N]
Output: AXV-TEST lines. Exit 0 only if every check passes, 1 on any failure, 2 on usage error.
"""
import json, sys

def main(argv):
    if len(argv) < 2 or argv[1].startswith("-"):
        print(__doc__.split("Usage:")[1].strip(), file=sys.stderr)
        return 2
    path, minrec = argv[1], 5
    rest = argv[2:]
    if rest:
        if len(rest) != 2 or rest[0] != "--min-records" or not rest[1].isdigit():
            print("usage: check_ts.py LOG [--min-records N]", file=sys.stderr)
            return 2
        minrec = int(rest[1])
    with open(path, "rb") as f:
        lines = f.read().replace(b"\r\n", b"\n").split(b"\n")
    recs, bad = [], 0
    for ln in lines:
        if not ln.startswith(b"{"):
            continue
        try:
            d = json.loads(ln.decode("utf-8"))
            if type(d["seq"]) is not int or type(d["ts"]) is not int or d["ts"] < 0:
                raise ValueError("seq/ts type")
            recs.append(d)
        except Exception:
            bad += 1
    recs.sort(key=lambda d: d["seq"])
    fails = 0
    def check(name, cond, why=""):
        nonlocal fails
        print(f"AXV-TEST {'PASS' if cond else 'FAIL'} klog_ts.{name}" + ("" if cond or not why else f" # {why}"))
        fails += (not cond)
    check("records_parse", bad == 0, f"{bad} unparsable JSON lines")
    check("count", len(recs) >= minrec, f"{len(recs)} records, want >= {minrec}")
    if recs:
        zero = [d["seq"] for d in recs if d["ts"] == 0]
        check("nonzero", not zero, f"{len(zero)} records with ts 0, first seq {zero[0] if zero else '-'}")
        back = [(a["seq"], a["ts"], b["ts"]) for a, b in zip(recs, recs[1:]) if b["ts"] < a["ts"]]
        check("monotone", not back, f"ts decreases after seq {back[0][0]}: {back[0][1]} -> {back[0][2]}" if back else "")
        check("advances", recs[-1]["ts"] > recs[0]["ts"], f"first {recs[0]['ts']}, last {recs[-1]['ts']}")
    else:
        for n in ("nonzero", "monotone", "advances"):
            check(n, False, "no records")
    return 1 if fails else 0

sys.exit(main(sys.argv))
