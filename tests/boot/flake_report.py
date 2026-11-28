#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""flake_report.py: turn flake-matrix results (JSONL) into a markdown report.

Input format (schema 1, written by flake_matrix.py, W07). One JSON object per line:
  {"schema":1,"type":"meta",...}                      ignored here
  {"schema":1,"type":"run","cell":{"firmware","accel","smp","ram","irqchip"},
   "repeat":int,"outcome":"pass|fail|timeout|crash|harness_error","rc":int,
   "elapsed_s":float,"note":str,"suspected_firmware_hang":bool,"run_dir":str|null}
  {"schema":1,"type":"end",...}                       ignored here
Lines whose type is not "run" are skipped silently. A run line with a different schema,
bad JSON, or without cell/outcome is counted as malformed and reported, never dropped quietly.

Counting: pass; timeout (includes suspected firmware hangs); fail (fail and crash);
harness_error is shown separately and excluded from the rate denominator.
rate = pass / (pass + timeout + fail), with a Wilson 95% interval.

Usage:
  flake_report.py RESULTS.jsonl [MORE.jsonl ...]            report to stdout
  flake_report.py ... --out REPORT.md                       report to a file
  flake_report.py ... --merge MERGED.jsonl                  also write the merged run lines
  flake_report.py ... --history docs/FLAKES.md --date D --label L
                                                            add or replace one dated row in the
                                                            history table of that file
Paths in the report are shown as <cache>/... placeholders; absolute home paths never appear.
"""
import argparse
import json
import math
import os
import sys
from collections import OrderedDict

SCHEMA = 1
Z95 = 1.959964
FAIL_OUTCOMES = ("fail", "crash")
KNOWN_OUTCOMES = ("pass", "fail", "crash", "timeout", "harness_error")
CELL_FIELDS = ("firmware", "accel", "smp", "ram", "irqchip")
HISTORY_MARK = "<!-- flake-history -->"
HISTORY_HEAD = ("| Date | Label | Runs | Pass | Timeout | Fail | Harness error | "
                "Pass rate (Wilson 95%) | Suspected hangs |\n"
                "|---|---|---|---|---|---|---|---|---|")


# ---------- statistics ----------

def wilson(k, n, z=Z95):
    """Wilson score interval for k successes in n trials. Returns (lo, hi); (None, None) if n == 0."""
    if n <= 0:
        return (None, None)
    p = k / n
    z2 = z * z
    denom = 1 + z2 / n
    centre = (p + z2 / (2 * n)) / denom
    half = z * math.sqrt(p * (1 - p) / n + z2 / (4 * n * n)) / denom
    return (max(0.0, centre - half), min(1.0, centre + half))


def pct(x):
    return "n/a" if x is None else f"{x * 100:.1f}%"


def fmt_rate(k, n):
    if n == 0:
        return "n/a"
    lo, hi = wilson(k, n)
    return f"{pct(k / n)} ({pct(lo)} to {pct(hi)})"


# ---------- loading ----------

def load(paths):
    """Return (runs, malformed) where malformed is a list of (source, lineno, reason)."""
    runs, bad, seen = [], [], set()
    for path in paths:
        with open(path, encoding="utf-8") as f:
            for no, line in enumerate(f, 1):
                line = line.strip()
                if not line:
                    continue
                try:
                    obj = json.loads(line)
                except ValueError:
                    bad.append((path, no, "not valid JSON"))
                    continue
                if not isinstance(obj, dict):
                    bad.append((path, no, "not a JSON object"))
                    continue
                if obj.get("type") != "run":
                    continue
                reason = check_run(obj)
                if reason:
                    bad.append((path, no, reason))
                elif line not in seen:  # same line in two files (overlapping merges) counts once
                    seen.add(line)
                    runs.append(obj)
    return runs, bad


def check_run(o):
    if o.get("schema") != SCHEMA:
        return f"schema {o.get('schema')!r}, expected {SCHEMA}"
    cell = o.get("cell")
    if not isinstance(cell, dict):
        return "missing cell"
    missing = [k for k in ("firmware", "accel") if k not in cell]
    if missing:
        return "cell lacks " + ",".join(missing)
    if "outcome" not in o:
        return "missing outcome"
    if o["outcome"] not in KNOWN_OUTCOMES:
        return f"unknown outcome {o['outcome']!r}"
    return None


def cell_key(o):
    c = o["cell"]
    return (str(o.get("case", "")),) + tuple(str(c.get(k, "default" if k == "irqchip" else "?"))
                                              for k in CELL_FIELDS)


def sort_key(key):
    case, fw, accel, smp, ram, irq = key
    try:
        smp_n = int(smp)
    except ValueError:
        smp_n = 10 ** 6
    return (case, fw, accel, smp_n, ram, irq)


# ---------- aggregation ----------

class Tally:
    __slots__ = ("pass_", "timeout", "fail", "herr", "hangs", "elapsed")

    def __init__(self):
        self.pass_ = self.timeout = self.fail = self.herr = self.hangs = 0
        self.elapsed = []

    def add(self, o):
        out = o["outcome"]
        if out == "pass":
            self.pass_ += 1
        elif out == "timeout":
            self.timeout += 1
            if o.get("suspected_firmware_hang"):
                self.hangs += 1
        elif out in FAIL_OUTCOMES:
            self.fail += 1
        else:
            self.herr += 1
        if isinstance(o.get("elapsed_s"), (int, float)):
            self.elapsed.append(float(o["elapsed_s"]))

    @property
    def n(self):
        """Runs that count toward the rate (harness errors excluded)."""
        return self.pass_ + self.timeout + self.fail

    @property
    def total(self):
        return self.n + self.herr


def tally(runs):
    cells = OrderedDict()
    for o in runs:
        cells.setdefault(cell_key(o), Tally()).add(o)
    return OrderedDict(sorted(cells.items(), key=lambda kv: sort_key(kv[0])))


def overall(cells):
    t = Tally()
    for c in cells.values():
        t.pass_ += c.pass_
        t.timeout += c.timeout
        t.fail += c.fail
        t.herr += c.herr
        t.hangs += c.hangs
    return t


def matched_pairs(cells):
    """(key_without_irqchip, default_tally, split_tally) where both exist, in sorted order."""
    out = []
    for key, t in cells.items():
        if key[5] != "default":
            continue
        other = key[:5] + ("split",)
        if other in cells:
            out.append((key[:5], t, cells[other]))
    return out


# ---------- paths ----------

def placeholder(path, home=None):
    """Show a run dir without any absolute home path: <cache>/... where possible."""
    if not path:
        return "(no run dir recorded)"
    p = str(path).replace("\\", "/")
    if p.startswith("<cache>"):
        return p
    home = (home if home is not None else os.path.expanduser("~")).replace("\\", "/").rstrip("/")
    for marker in ("/.cache/axiovarn/", ".cache/axiovarn/"):
        i = p.find(marker)
        if i != -1:
            return "<cache>/" + p[i + len(marker):]
    if not p.startswith("/"):
        return p
    if home and (p == home or p.startswith(home + "/")):
        p = "<home>" + p[len(home):]
    parts = [x for x in p.split("/") if x]
    return "<path>/" + "/".join(parts[-2:]) if len(parts) > 2 else p


# ---------- report ----------

def md_cell(s):
    return str(s).replace("|", "\\|").replace("\n", " ")


def label(key, show_case):
    case, fw, accel, smp, ram, irq = key
    s = f"{fw} {accel} smp={smp} ram={ram} irqchip={irq}"
    return f"{case}: {s}" if show_case and case else s


def report(runs, bad, sources=(), home=None):
    L = []
    cells = tally(runs)
    show_case = len({k[0] for k in cells}) > 1
    tot = overall(cells)
    L.append("# Flake report")
    L.append("")
    L.append(f"Runs: {tot.total} in {len(cells)} cell(s) from {len(sources)} file(s). "
             f"Harness errors ({tot.herr}) are excluded from rates.")
    if bad:
        L.append("")
        L.append(f"**Malformed result lines: {len(bad)}** (not counted):")
        for src, no, why in bad[:20]:
            L.append(f"- {md_cell(os.path.basename(src))}:{no}: {md_cell(why)}")
        if len(bad) > 20:
            L.append(f"- ... and {len(bad) - 20} more")
    if not runs:
        L.append("")
        L.append("No runs to report.")
        return "\n".join(L) + "\n"

    L += ["", "## Per cell", "",
          "| Cell | n | Pass | Timeout | Fail | Harness error | Pass rate (Wilson 95%) |",
          "|---|---|---|---|---|---|---|"]
    for key, t in cells.items():
        L.append(f"| {md_cell(label(key, show_case))} | {t.n} | {t.pass_} | {t.timeout} | "
                 f"{t.fail} | {t.herr} | {fmt_rate(t.pass_, t.n)} |")
    L.append(f"| **All cells** | {tot.n} | {tot.pass_} | {tot.timeout} | {tot.fail} | {tot.herr} | "
             f"{fmt_rate(tot.pass_, tot.n)} |")

    L += ["", "## Default vs split irqchip", ""]
    pairs = matched_pairs(cells)
    if not pairs:
        L.append("No matched cells (a cell with both irqchip=default and irqchip=split).")
    else:
        L += ["| Cell | default | split | split minus default | Intervals |",
              "|---|---|---|---|---|"]
        for base, d, s in pairs:
            key = base + ("-",)
            name = label(key, show_case).replace(" irqchip=-", "")
            L.append(f"| {md_cell(name)} | {fmt_rate(d.pass_, d.n)} (n={d.n}) | "
                     f"{fmt_rate(s.pass_, s.n)} (n={s.n}) | {diff_text(d, s)} | {overlap_text(d, s)} |")
        L += ["",
              "Overlapping Wilson intervals mean this data cannot tell the two settings apart; "
              "it does not show that they are the same. Non-overlap is a strong hint, not a proof."]

    L += ["", "## Suspected firmware hangs", ""]
    hangs = [o for o in runs if o["outcome"] == "timeout" and o.get("suspected_firmware_hang")]
    if not hangs:
        L.append("None.")
    else:
        L += ["| Cell | Repeat | Elapsed (s) | Note | Run dir |", "|---|---|---|---|---|"]
        for o in hangs:
            L.append(row_for_run(o, show_case, home, with_outcome=False))

    L += ["", "## Failing runs", ""]
    fails = [o for o in runs if o["outcome"] != "pass" and not o.get("suspected_firmware_hang")]
    if not fails:
        L.append("None.")
    else:
        L += ["| Cell | Repeat | Outcome | Elapsed (s) | Note | Run dir |", "|---|---|---|---|---|---|"]
        for o in fails:
            L.append(row_for_run(o, show_case, home, with_outcome=True))
    return "\n".join(L) + "\n"


def diff_text(d, s):
    if d.n == 0 or s.n == 0:
        return "n/a"
    delta = (s.pass_ / s.n - d.pass_ / d.n) * 100
    return f"{delta:+.1f} points"


def overlap_text(d, s):
    if d.n == 0 or s.n == 0:
        return "n/a"
    dl, dh = wilson(d.pass_, d.n)
    sl, sh = wilson(s.pass_, s.n)
    if dl <= sh and sl <= dh:
        return "overlap: no demonstrated difference"
    return "do not overlap: likely different"


def row_for_run(o, show_case, home, with_outcome):
    key = cell_key(o)
    el = o.get("elapsed_s")
    el = f"{el:.1f}" if isinstance(el, (int, float)) else "?"
    cols = [md_cell(label(key, show_case)), md_cell(o.get("repeat", "?"))]
    if with_outcome:
        cols.append(md_cell(o["outcome"]))
    cols += [el, md_cell(o.get("note", "")), "`" + placeholder(o.get("run_dir"), home) + "`"]
    return "| " + " | ".join(cols) + " |"


# ---------- merge ----------

def merge_lines(paths, out):
    """Write the run lines of all inputs to out, skipping exact duplicate lines. Returns count."""
    seen, n = set(), 0
    with open(out, "w", encoding="utf-8") as w:
        for path in paths:
            with open(path, encoding="utf-8") as f:
                for line in f:
                    line = line.strip()
                    if not line or line in seen:
                        continue
                    try:
                        obj = json.loads(line)
                    except ValueError:
                        continue
                    if isinstance(obj, dict) and obj.get("type") == "run":
                        seen.add(line)
                        w.write(line + "\n")
                        n += 1
    return n


# ---------- history ----------

def history_row(runs, date, label_):
    cells = tally(runs)
    t = overall(cells)
    return (f"| {md_cell(date)} | {md_cell(label_)} | {t.total} | {t.pass_} | {t.timeout} | "
            f"{t.fail} | {t.herr} | {fmt_rate(t.pass_, t.n)} | {t.hangs} |")


def update_history(path, runs, date, label_):
    """Insert or replace the row for (date, label) in the history table of path."""
    row = history_row(runs, date, label_)
    prefix = f"| {md_cell(date)} | {md_cell(label_)} |"
    text = ""
    if os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            text = f.read()
    lines = text.splitlines()
    if HISTORY_MARK not in lines:
        if lines and lines[-1].strip():
            lines.append("")
        lines += ["## History", "", HISTORY_MARK, HISTORY_HEAD]
    idx = lines.index(HISTORY_MARK)
    end = idx + 1
    while end < len(lines) and lines[end].startswith("|"):
        end += 1
    body = lines[idx + 1:end]
    if not body:
        body = HISTORY_HEAD.splitlines()
    body = [b for b in body if not b.startswith(prefix)] + [row]
    lines[idx + 1:end] = body
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    return row


# ---------- CLI ----------

def main(argv=None):
    ap = argparse.ArgumentParser(description="Markdown report from flake-matrix JSONL results.")
    ap.add_argument("results", nargs="+", help="results.jsonl file(s); several are combined")
    ap.add_argument("--out", help="write the report here instead of stdout")
    ap.add_argument("--merge", metavar="FILE", help="also write the combined run lines to FILE")
    ap.add_argument("--history", metavar="FILE",
                    help="add or replace this run's dated row in the history table of FILE")
    ap.add_argument("--date", help="date for --history (YYYY-MM-DD); required with --history")
    ap.add_argument("--label", default="", help="short label for the --history row")
    a = ap.parse_args(argv)
    if a.history and not a.date:
        ap.error("--history needs --date")
    try:
        runs, bad = load(a.results)
        if a.merge:
            merge_lines(a.results, a.merge)
    except OSError as e:
        print(f"flake_report: {e}", file=sys.stderr)
        return 2
    text = report(runs, bad, a.results)
    if a.out:
        with open(a.out, "w", encoding="utf-8") as f:
            f.write(text)
    else:
        sys.stdout.write(text)
    if a.history:
        update_history(a.history, runs, a.date, a.label)
    return 0


if __name__ == "__main__":
    sys.exit(main())
