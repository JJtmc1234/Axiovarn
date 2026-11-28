#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Syscall compatibility coverage matrix (T014).

Reads the Linux subset from kernel/include/ax/syscall.h and the AXT markers in
userspace/tests/syscall-compat/*/ test sources, writes docs/SYSCALL-COMPAT-COVERAGE.md.

Marker format (one block per test case, // or * comment lines):
  AXT-TEST: <name>
  AXT-COVERS: openat,close
  AXT-ERRNO: openat=ENOENT,EACCES; close=EBADF
  AXT-EVIDENCE: HOST-ORACLE | HOST-MODEL | HOST-TOOL | QEMU

A placeholder test (evidence starts with NONE) may write `AXT-COVERS: none`, or omit COVERS, or name
syscalls outside the subset; none of that is a problem and nothing is attributed to it.
`AXT-COVERS: none` is also allowed with any other label (a helper test such as a PR_SET_DUMPABLE check, or one
whose syscall is outside the subset): the test is kept but attributes nothing to any syscall.

Counting rules (L10 ruling): only tests labelled HOST-ORACLE or QEMU count as coverage.
Tests with any other evidence text (HOST-MODEL, HOST-TOOL, "DEVIATION (no host oracle ...)",
"NONE ...") are listed separately as "no oracle". Skipped tests count as uncovered.
Without --results a test is skipped if its label says so (NONE/none/SKIP) ; with --results FILE
(concatenated run output: "ok N name", "ok N name # SKIP ...", "not ok N name # ...") the run
decides: skipped => uncovered, failing => listed as failing and uncovered, absent => reported.

Core-dump scan (always run): host tests must never raise or provoke a core-dumping signal (systemd-coredump
pops a notification on the desktop even with ulimit -c 0). Every .c/.h under syscall-compat/ except coverage/
is scanned, with comments and string/char literals blanked, for SIGSEGV SIGABRT SIGBUS SIGFPE SIGILL SIGQUIT
SIGSYS SIGXCPU SIGXFSZ SIGTRAP (also with an AX_ prefix), abort(), raise() and __builtin_trap. A hit is printed
as file:line and makes the tool exit 1 (also in --check). There is no allowlist: a test that must fault on
purpose needs L10's decision first. This is a static name scan, not a proof: a numeric signal or computed
number (kill(pid, 11)) is not caught.

Usage: coverage.py [--check] [--negative] [--root DIR] [--results FILE]
  --check     exit 1 if the generated doc differs from docs/SYSCALL-COMPAT-COVERAGE.md, or the core scan hits.
  --negative  self-test: plants violations in a scratch copy of the group sources and requires the scan to
              find them (and to ignore the same words in comments/strings); exit 0 only if it does.
The doc contains no timestamps so it is deterministic. Evidence labels are copied
from the test markers; this tool never runs anything and cannot verify them.
"""
import argparse
import re
import sys
from pathlib import Path

LABELS = ["QEMU", "HOST-ORACLE", "HOST-MODEL", "HOST-TOOL"]  # strongest first
ORACLE = ("QEMU", "HOST-ORACLE")  # the only labels that count as evidence
ERRNO_RE = re.compile(r"^E[A-Z0-9]+$")
SRC_EXT = {".c", ".h", ".S", ".s", ".cc", ".cpp"}
MARK = re.compile(r"^\s*(?://+|/?\*+)?\s*AXT-(TEST|COVERS|ERRNO|EVIDENCE)\s*:\s*(.*?)\s*(?:\*/)?\s*$")


def subset(root):
    text = (root / "kernel/include/ax/syscall.h").read_text()
    block = text.split("#define AX_LINUX_SYSCALLS(X)", 1)[1].split("\n\n", 1)[0]
    return {n: int(v) for n, v in re.findall(r"X\((\w+),\s*(\d+)\)", block)}


def parse_file(path, rel, problems):
    code_tests = {}
    cases, cur = [], None
    text = path.read_text(errors="replace")
    for m in re.finditer(r"^\s*AXT_TEST\((\w+)\)", text, re.M):
        code_tests.setdefault(m.group(1), text.count("\n", 0, m.start()) + 1)
    for i, line in enumerate(text.splitlines(), 1):
        m = MARK.match(line)
        if not m:
            continue
        key, val = m.groups()
        if key == "TEST":
            cur = {"name": val, "file": rel, "line": i, "covers": [], "errno": {}, "errno_lines": [], "evidence": None, "ev_raw": None}
            cases.append(cur)
            continue
        if cur is None:
            problems.append(f"{rel}:{i}: AXT-{key} before any AXT-TEST")
            continue
        if key == "COVERS":
            cur["covers"] += [s.strip() for s in val.split(",") if s.strip()]
        elif key == "ERRNO":
            cur["errno_lines"].append((i, val))
        elif key == "EVIDENCE":
            cur["ev_raw"] = val
            cur["evidence"] = val if val in LABELS else None
    amb = {}
    for c in cases:
        for i, val in c["errno_lines"]:
            for part in val.split(";"):
                part = part.strip()
                if not part:
                    continue
                if "=" in part:
                    sc, es = (x.strip() for x in part.split("=", 1))
                elif len(c["covers"]) == 1:
                    sc, es = c["covers"][0], part
                else:
                    amb.setdefault(i, []).append(part)
                    continue
                # "A|B" means the test accepts either errno and pins neither: valid marker, not counted
                names_ = [e.strip().removeprefix("AX_") for e in es.split(",") if e.strip() and "|" not in e]
                bad = [e for e in names_ if not ERRNO_RE.match(e)]
                if bad:
                    problems.append(f"{rel}:{i}: AXT-ERRNO items {bad} are not errno names; ignored")
                c["errno"].setdefault(sc, set()).update(e for e in names_ if ERRNO_RE.match(e))
    for i, parts in sorted(amb.items()):
        problems.append(f"{rel}:{i}: AXT-ERRNO {','.join(parts)} has no syscall= and the test covers several "
                        "syscalls; not counted (write syscall=ERRNO)")
    names = {c["name"] for c in cases}
    for n, ln in sorted(code_tests.items(), key=lambda kv: kv[1]):
        if n not in names:
            problems.append(f"{rel}:{ln}: AXT_TEST({n}) has no // AXT-TEST: marker")
    for c in cases:
        if c["name"] not in code_tests:
            problems.append(f"{rel}:{c['line']}: marker '{c['name']}' has no AXT_TEST({c['name']}) in this file")
    return cases


def read_results(path, problems):
    """Parse concatenated runner output into {test name: pass|skip|fail}."""
    res = {}
    for line in Path(path).read_text(errors="replace").splitlines():
        m = re.match(r"^(not ok|ok) \d+ (\w+)(?: # (.*))?$", line)
        if not m:
            continue
        kind, name, rest = m.groups()
        st = "fail" if kind == "not ok" else ("skip" if rest and rest.startswith("SKIP") else "pass")
        if name in res and res[name] != st:
            problems.append(f"results: test '{name}' appears twice with different results")
        res[name] = st
    return res


def status_of(c, results):
    if results is not None:
        return results.get(c["name"])  # None: not in the results
    if re.match(r"(?i)\s*(none|skip)", c["ev_raw"] or ""):
        return "skip"
    return "pass"  # static assumption, stated in the doc header


def generate(root, results_path=None):
    sub = subset(root)
    problems, cases = [], []
    base = root / "userspace/tests/syscall-compat"
    for p in sorted(base.rglob("*")):
        if p.is_file() and p.suffix in SRC_EXT and p.relative_to(base).parts[0] not in ("coverage", "framework"):
            cases += parse_file(p, str(p.relative_to(root)), problems)
    seen = {}
    for c in cases:
        if c["name"] in seen:
            problems.append(f"{c['file']}:{c['line']}: duplicate test name '{c['name']}' (also {seen[c['name']]})")
        seen[c["name"]] = f"{c['file']}:{c['line']}"
    results = read_results(results_path, problems) if results_path else None
    per = {n: {"ok": [], "noor": [], "skip": [], "fail": [], "errno": set(), "ev": set()} for n in sub}
    for c in cases:
        if c["ev_raw"] is None:
            problems.append(f"{c['file']}:{c['line']}: test '{c['name']}' has no AXT-EVIDENCE")
        placeholder = bool(re.match(r"(?i)\s*none", c["ev_raw"] or ""))
        explicit_none = [x.lower() for x in c["covers"]] == ["none"]
        if explicit_none:   # helper/infrastructure test (e.g. a PR_SET_DUMPABLE check): any label, attributes nothing
            c["covers"] = []
            continue
        if not c["covers"] and not placeholder:
            problems.append(f"{c['file']}:{c['line']}: test '{c['name']}' has no AXT-COVERS")
        if placeholder:  # always-skip placeholder: attributes nothing, may name out-of-subset calls
            c["covers"] = [x for x in c["covers"] if x in sub]
        st = status_of(c, results)
        if st is None:
            problems.append(f"{c['file']}:{c['line']}: test '{c['name']}' is not in the results; counted as skipped")
            st = "skip"
        counted = st == "pass" and c["evidence"] in ORACLE
        for s in c["covers"]:
            if s not in sub:
                problems.append(f"{c['file']}:{c['line']}: '{s}' is not in the Linux subset")
                continue
            if st == "pass":
                per[s]["ok" if counted else "noor"].append(c["name"])
            else:
                per[s][st].append(c["name"])
            if counted:
                per[s]["ev"].add(c["evidence"])
        for s, es in c["errno"].items():
            if s not in sub:
                problems.append(f"{c['file']}:{c['line']}: AXT-ERRNO syscall '{s}' is not in the subset")
            elif s not in c["covers"]:
                problems.append(f"{c['file']}:{c['line']}: AXT-ERRNO '{s}' not listed in AXT-COVERS of '{c['name']}'")
            elif counted:
                per[s]["errno"] |= es
    order = sorted(sub, key=lambda k: sub[k])
    covered = [n for n in order if per[n]["ok"]]
    unc = [n for n in order if not per[n]["ok"]]
    out = ["<!-- SPDX-License-Identifier: MIT -->",
           "# Syscall compatibility coverage",
           "",
           "Generated by `userspace/tests/syscall-compat/coverage/coverage.py`; do not edit. "
           "`coverage.py --check` fails when this file is stale.",
           "Counts come from `AXT-*` markers in the test sources. Labels are the test authors' claims; "
           "this tool does not run tests and cannot verify them (see docs/SYSCALL-COMPAT-REVIEW.md).",
           "Only HOST-ORACLE and QEMU tests count. Other labels are listed as no oracle. Skipped tests are uncovered. "
           + ("Run status comes from the results file given with --results."
              if results is not None else
              "No results file was given: a test counts as run unless its label says NONE/SKIP (static)."),
           "",
           f"Subset: {len(sub)} syscalls. Tests: {len(cases)}. "
           f"Covered: {len(covered)}. Uncovered: {len(unc)}.",
           "",
           "| Syscall | Nr | Tests | Error cases covered | Evidence | No oracle | Skipped | Failing |",
           "|---|---|---|---|---|---|---|---|"]
    for n in order:
        v = per[n]
        ev = ", ".join(l for l in LABELS if l in v["ev"]) or "none"
        out.append(f"| {n} | {sub[n]} | {len(v['ok'])} | {', '.join(sorted(v['errno'])) or '-'} | {ev} "
                   f"| {len(v['noor']) or '-'} | {len(v['skip']) or '-'} | {len(v['fail']) or '-'} |")
    out += ["", "## Uncovered syscalls", "", ", ".join(unc) if unc else "None.", ""]
    for key, title in (("noor", "No oracle (not counted)"), ("skip", "Skipped (not counted)"),
                       ("fail", "Failing (not counted)")):
        rows = sorted({(t, n) for n in order for t in per[n][key]})
        out += [f"## {title}", ""]
        names = sorted({t for t, _ in rows})
        out += [f"- {t}: {', '.join(n for n in order if t in per[n][key])}" for t in names] or ["None."]
        out.append("")
    out += ["## Marker problems", ""]
    out += [f"- {p}" for p in problems] if problems else ["None."]
    return "\n".join(out) + "\n", problems


CORE_RE = re.compile(r"\b(?:AX_)?SIG(?:SEGV|ABRT|BUS|FPE|ILL|QUIT|SYS|XCPU|XFSZ|TRAP)\b"
                     r"|\b(?:abort|raise)\s*\(|\b__builtin_trap\b")


def blank_noncode(text):
    """Replace comments and string/char literals by spaces, keeping newlines (so line numbers stay)."""
    out, i, n = [], 0, len(text)
    while i < n:
        c, d = text[i], text[i:i + 2]
        if d == "//":
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i)); i = j
        elif d == "/*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("".join(ch if ch == "\n" else " " for ch in text[i:j])); i = j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            j = min(j + 1, n)
            out.append("".join(ch if ch == "\n" else " " for ch in text[i:j])); i = j
        else:
            out.append(c); i += 1
    return "".join(out)


def core_scan(root):
    base = Path(root) / "userspace/tests/syscall-compat"
    hits = []
    for f in sorted(base.rglob("*")):
        if f.suffix not in (".c", ".h") or "coverage" in f.relative_to(base).parts[:1]:
            continue
        code = blank_noncode(f.read_text(errors="replace"))
        for ln, line in enumerate(code.splitlines(), 1):
            m = CORE_RE.search(line)
            if m:
                hits.append(f"{f.relative_to(root)}:{ln}: '{m.group(0).strip()}' can raise a core-dumping signal")
    return hits


def negative(root):
    import shutil, tempfile
    cache = Path.home() / ".cache/axiovarn"
    cache.mkdir(parents=True, exist_ok=True)
    tmp = Path(tempfile.mkdtemp(prefix="cov-neg.", dir=cache))
    try:
        dst = tmp / "userspace/tests/syscall-compat"
        shutil.copytree(Path(root) / "userspace/tests/syscall-compat", dst, ignore=shutil.ignore_patterns("coverage"))
        if core_scan(tmp):
            print("negative: the unmodified copy already has hits; cannot self-test", file=sys.stderr)
            return 1
        probe = dst / "zz_probe" / "probe.c"
        probe.parent.mkdir()
        bad = ["kill(1, SIGSEGV);", "raise(AX_SIGABRT);", "abort ();", "__builtin_trap();", "x = SIGXFSZ;", "y = SIGBUS;"]
        ok_text = ['// SIGSEGV in a comment', '/* abort() and\n SIGILL in a block comment */', 'puts("raise(SIGQUIT) in a string");',
                   "char c = 'a'; int SIGSEGVx = 0; int my_abort(void);"]
        probe.write_text("\n".join(ok_text) + "\n")
        if core_scan(tmp):
            print("negative: FAIL, comments/strings/identifiers were flagged:", *core_scan(tmp), sep="\n  ", file=sys.stderr)
            return 1
        missed = []
        for b in bad:
            probe.write_text("\n".join(ok_text) + "\nvoid f(void){ " + b + " }\n")
            hits = core_scan(tmp)
            if len(hits) != 1 or not hits[0].startswith("userspace/tests/syscall-compat/zz_probe/probe.c:6:"):
                missed.append((b, hits))
        if missed:
            print("negative: FAIL, planted violations not found exactly once:", *missed, sep="\n  ", file=sys.stderr)
            return 1
        print(f"negative: PASS ({len(bad)} planted violations found, comments/strings ignored)")
        return 0
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--negative", action="store_true")
    ap.add_argument("--root", default=None)
    ap.add_argument("--results", default=None, help="concatenated runner output")
    a = ap.parse_args()
    root = Path(a.root) if a.root else Path(__file__).resolve().parents[4]
    if a.negative:
        return negative(root)
    hits = core_scan(root)
    for h in hits:
        print(h, file=sys.stderr)
    doc, problems = generate(root, a.results)
    target = root / "docs/SYSCALL-COMPAT-COVERAGE.md"
    if a.check:
        if not target.exists() or target.read_text() != doc:
            print("SYSCALL-COMPAT-COVERAGE.md is stale or missing; run coverage.py", file=sys.stderr)
            return 1
        print("coverage doc up to date" + ("" if hits else "; core-signal scan clean"))
        return 1 if hits else 0
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(doc)
    print(f"wrote {target}; {len(problems)} marker problem(s); {len(hits)} core-signal hit(s)")
    return 1 if hits else 0


if __name__ == "__main__":
    sys.exit(main())
