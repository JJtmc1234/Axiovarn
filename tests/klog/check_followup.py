#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Judge QEMU serial captures for the klog follow-up tests (T011): panic path and timestamps.

Reads a log file and the QEMU exit code that run-qemu.sh returned; it never runs QEMU. A pass
means the GIVEN capture meets the rule. Modes:
  panic    kernel built with the test-only panic trigger (AX_KLOG_PANIC_TEST)
  control  same kernel WITHOUT the trigger (negative control)
  ts       timestamps: every record has ts > 0, ts never decreases, clock calibrated mid-run
Usage: check_followup.py MODE LOG --exit N [--expect-exit M]
Output: AXV-TEST lines (docs/DECISIONS.md). Exit 0 only if every check passes.
"""
import json, sys

TRIG = "klog panic test trigger"
PANIC_LINE = "AXIOVARN PANIC: " + TRIG
LEVELS = {"err", "warn", "info", "debug", "panic"}

def load(path):
    with open(path, "rb") as f:
        return f.read().replace(b"\r\n", b"\n").split(b"\n")

def parse(lines):
    """Returns (records, problems). A JSON line is any line starting with '{'."""
    recs, bad = [], []
    for i, ln in enumerate(lines):
        if not ln.startswith(b"{"):
            continue
        try:
            obj = json.loads(ln.decode("utf-8"), object_pairs_hook=lambda p: p)
            keys = [k for k, _ in obj]
            d = dict(obj)
            assert keys[0] == "v" and d["v"] == 1 and len(keys) == len(set(keys))
            for k in ("seq", "ts", "cpu"):
                assert type(d[k]) is int and d[k] >= 0
            for k in ("lvl", "sub", "msg"):
                assert type(d[k]) is str
            assert d["lvl"] in LEVELS and d.get("trunc", True) is True
            d["_line"] = i
            recs.append(d)
        except Exception as e:
            bad.append((i + 1, repr(e)[:60]))
    return recs, bad

def contiguous(recs):
    return all(b["seq"] == a["seq"] + 1 for a, b in zip(recs, recs[1:]))

class R:
    def __init__(self, suite): self.suite, self.p, self.f = suite, 0, 0
    def ok(self, name, cond, why=""):
        print(f"AXV-TEST {'PASS' if cond else 'FAIL'} {self.suite}.{name}" + ("" if cond or not why else f" # {why}"))
        self.p += bool(cond); self.f += (not cond)

def mode_panic(lines, exit_code, want, r):
    text = [l.decode("utf-8", "replace") for l in lines]
    idx = [i for i, l in enumerate(text) if l == PANIC_LINE]
    r.ok("panic_text_once_at_col0", len(idx) == 1, f"found {len(idx)}")
    if len(idx) != 1:
        return
    pi = idx[0]
    r.ok("klog_tail_header_follows", pi + 1 < len(text) and text[pi + 1] == "klog tail:")
    pre, post = parse(lines[:pi])[0], None
    recs_all, bad = parse(lines)
    r.ok("all_json_lines_strict", not bad, str(bad[:2]))
    post = [d for d in recs_all if d["_line"] > pi]
    pre = [d for d in recs_all if d["_line"] < pi]
    r.ok("pre_panic_dump_present_contiguous", len(pre) >= 1 and contiguous(pre))
    r.ok("no_panic_record_before_panic", all(d["lvl"] != "panic" for d in pre))
    r.ok("post_panic_jsonl_bounded_1_to_16", 1 <= len(post) <= 16, f"{len(post)} records")
    r.ok("post_panic_jsonl_contiguous", len(post) >= 1 and contiguous(post))
    last = post[-1] if post else {}
    r.ok("final_record_is_panic_v1", bool(post) and last.get("lvl") == "panic" and last.get("v") == 1
         and last.get("sub") == "panic" and last.get("msg") == TRIG)
    r.ok("exactly_one_panic_record", sum(d["lvl"] == "panic" for d in post) == 1)
    last_json_line = max((d["_line"] for d in post), default=-1)
    r.ok("nothing_after_final_record", all(not l.strip() for l in text[last_json_line + 1:]))
    tail_text = text[pi + 2: min([d["_line"] for d in post], default=len(text))]
    r.ok("text_tail_ends_with_panic_line", any(l.rstrip().endswith("panic " + TRIG) for l in tail_text[-2:]),
         "last text tail line: " + (tail_text[-1] if tail_text else "none"))
    r.ok("text_tail_bounded_le_16", len([l for l in tail_text if l.strip()]) <= 16)
    r.ok("exit_code_exact", exit_code == want, f"got {exit_code}, want {want}")

def mode_control(lines, exit_code, want, r):
    text = b"\n".join(lines).decode("utf-8", "replace")
    recs, bad = parse(lines)
    r.ok("all_json_lines_strict", not bad, str(bad[:2]))
    r.ok("dump_present_contiguous", len(recs) >= 1 and contiguous(recs))
    r.ok("no_panic_text", "AXIOVARN PANIC" not in text and TRIG not in text)
    r.ok("no_panic_level_record", all(d["lvl"] != "panic" for d in recs))
    r.ok("exit_code_exact", exit_code == want, f"got {exit_code}, want {want}")

def mode_ts(lines, exit_code, want, r):
    recs, bad = parse(lines)
    pi = next((i for i, l in enumerate(lines) if l.startswith(b"AXIOVARN PANIC")), None)
    if pi is not None:               # only the first (full) dump; the panic tail repeats seqs
        recs = [d for d in recs if d["_line"] < pi]
    r.ok("has_records", len(recs) >= 4, f"{len(recs)}")
    r.ok("every_ts_nonzero", bool(recs) and all(d["ts"] > 0 for d in recs))
    r.ok("ts_never_decreases", all(b["ts"] >= a["ts"] for a, b in zip(recs, recs[1:])))
    init = [d for d in recs if d["sub"] == "ts" and d["msg"].startswith("ax_clock_init rc=0 ")]
    r.ok("clock_init_ok_record", len(init) == 1 and "src=none" not in init[0]["msg"] if init else False,
         init[0]["msg"] if init else "missing")
    if init:
        after = [d for d in recs if d["seq"] > init[0]["seq"]]
        r.ok("two_records_after_calibration", len(after) >= 2)
        r.ok("ts_strictly_increases_after_calibration",
             all(b["ts"] > a["ts"] for a, b in zip([init[0]] + after, after)))
    if want is not None:
        r.ok("exit_code_exact", exit_code == want, f"got {exit_code}, want {want}")

def main(argv):
    if len(argv) < 5 or "--exit" not in argv:
        print(__doc__); return 2
    mode, path = argv[1], argv[2]
    code = int(argv[argv.index("--exit") + 1])
    want = int(argv[argv.index("--expect-exit") + 1]) if "--expect-exit" in argv else None
    lines = load(path)
    r = R("klog_" + mode)
    print(f"AXV-TEST BEGIN klog_{mode}")
    print(f"# QEMU exit code recorded: {code} (isa-debug-exit guest value = {(code - 1) // 2:#x} when odd)")
    {"panic": mode_panic, "control": mode_control, "ts": mode_ts}[mode](lines, code, want, r)
    print(f"AXV-TEST END klog_{mode} pass={r.p} fail={r.f} skip=0")
    return 1 if r.f else 0

if __name__ == "__main__":
    sys.exit(main(sys.argv))
