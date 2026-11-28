#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""AXV-TEST serial marker parser (T004, owner L08-W02).

Marker format (lines at column 0, no spaces inside <suite>/<case>):
  AXV-TEST BEGIN <suite>
  AXV-TEST PASS <suite>.<case>
  AXV-TEST FAIL <suite>.<case> <reason>
  AXV-TEST SKIP <suite>.<case> <reason>
  AXV-TEST END <suite> pass=<n> fail=<n> skip=<n>

A suite passes only if it has exactly one BEGIN and one END, fail=0, and the
END counts equal the case lines actually seen. Anything else is a problem.
Lines that do not start with "AXV-TEST " at column 0 are noise and ignored.
Lines that start with "AXV-TEST" (even corrupted) but are malformed are problems, never ignored.

Library: parse(text, expect_suites=None) -> Result
CLI:     axv_parse.py [--json] [--expect SUITE ...] serial.log   (exit 0 ok, 1 not ok, 2 usage/IO)
"""
import argparse
import json
import re
import sys
from dataclasses import dataclass, field

PREFIX = "AXV-TEST"
_COUNT_RE = re.compile(r"^(pass|fail|skip)=(\d+)$")


@dataclass
class Suite:
    name: str
    begun: bool = False
    ended: bool = False
    _cases: dict = field(default_factory=dict)  # case id -> (status, reason)
    end_counts: dict = None
    problems: list = field(default_factory=list)

    def seen(self, status):
        return sum(1 for s, _ in self._cases.values() if s == status)

    @property
    def cases(self):
        return [{"name": k, "status": s, "reason": r} for k, (s, r) in self._cases.items()]

    @property
    def complete(self):
        return self.begun and self.ended

    pass_n = property(lambda self: self.seen("PASS"))
    fail_n = property(lambda self: self.seen("FAIL"))
    skip_n = property(lambda self: self.seen("SKIP"))

    @property
    def ok(self):
        return self.begun and self.ended and not self.problems and self.seen("FAIL") == 0

    def to_dict(self):
        return {
            "name": self.name, "ok": self.ok, "begun": self.begun, "ended": self.ended,
            "pass": self.seen("PASS"), "fail": self.seen("FAIL"), "skip": self.seen("SKIP"),
            "end_counts": self.end_counts, "problems": self.problems,
            "cases": self.cases,
        }


@dataclass
class Result:
    suites: dict = field(default_factory=dict)  # insertion ordered
    problems: list = field(default_factory=list)  # global problems (with line numbers)
    marker_lines: int = 0

    @property
    def ok(self):
        return bool(self.suites) and not self.problems and all(s.ok for s in self.suites.values())

    def to_dict(self):
        return {
            "ok": self.ok, "marker_lines": self.marker_lines, "problems": self.problems,
            "suites": [s.to_dict() for s in self.suites.values()],
            "totals": {k: sum(s.seen(k.upper()) for s in self.suites.values()) for k in ("pass", "fail", "skip")},
        }

    def all_problems(self):
        out = list(self.problems)
        for s in self.suites.values():
            out += [f"suite {s.name}: {p}" for p in s.problems]
            if s.begun and not s.ended:
                out.append(f"suite {s.name}: missing END (crash, hang or timeout)")
            if s.ended and not s.begun:
                out.append(f"suite {s.name}: END without BEGIN")
            if s.seen("FAIL"):
                out.append(f"suite {s.name}: {s.seen('FAIL')} case(s) FAILED")
        return out


# Terminal escape sequences a console may emit around a marker line.
_ESC = (r"\x1b(?:"
        r"\[[0-?]*[ -/]*[@-~]"          # CSI: ESC [ params intermediates final
        r"|\][^\x07\x1b]*(?:\x07|\x1b\\)"  # OSC: ESC ] ... BEL | ESC \
        r"|[@-Z\\-_a-z0-9=>]"           # two-byte: ESC c, ESC 7, ESC M, ...
        r")")
_LEAD_ESC = re.compile(r"^(?:" + _ESC + r")+")
_TRAIL_ESC = re.compile(r"(?:" + _ESC + r")+$")
_ALL_ESC = re.compile(_ESC)
_CTRL = re.compile(r"[\x00-\x08\x0b-\x1f\x7f]")


def clean_line(line):
    """Strip escape sequences from the start and end of one line (CR/LF already split off).

    Only LEADING and TRAILING sequences are removed, so a marker is still
    matched at the start of the cleaned line, and an escape in the middle of a
    marker line is left in place (it then fails marker validation).
    """
    line = _LEAD_ESC.sub("", line)
    return _TRAIL_ESC.sub("", line)


def clean_text(text):
    """Whole-text cleanup for substring checks such as the boot banner: all escapes removed, CR dropped."""
    if isinstance(text, (bytes, bytearray)):
        text = bytes(text).decode("utf-8", errors="replace")
    return _ALL_ESC.sub("", text).replace("\r\n", "\n").replace("\r", "\n")


def _lines(text):
    if isinstance(text, (bytes, bytearray)):
        text = bytes(text).decode("utf-8", errors="replace")
    # CRLF and bare CR line ends both count as line breaks, as serial consoles mix them.
    return re.split(r"\r\n|\n|\r", text)


def parse(text, expect_suites=None):
    res = Result()
    cur = None  # currently open suite
    for lineno, raw in enumerate(_lines(text), 1):
        line = clean_line(raw)
        if not line.startswith(PREFIX):
            continue  # noise, including markers not at column 0
        res.marker_lines += 1
        if _CTRL.search(line):
            res.problems.append(f"line {lineno}: control character inside marker: {line[:120]!r}")
            continue
        parts = line.split(" ")
        # Exact single-space separation: empty tokens mean stray/double spaces.
        verb = parts[1] if len(parts) > 1 else ""
        if parts[0] != PREFIX:  # e.g. AXV-TEST-X or AXV-TEST<tab>: corrupted marker, never silently ignored
            res.problems.append(f"line {lineno}: malformed marker prefix: {line[:120]!r}")
            continue

        def bad(msg):
            res.problems.append(f"line {lineno}: {msg}: {line[:120]!r}")

        if verb == "BEGIN":
            if len(parts) != 3 or not parts[2]:
                bad("malformed BEGIN"); continue
            name = parts[2]
            if cur is not None:
                res.suites[cur].problems.append(f"line {lineno}: BEGIN {name} while suite still open (nested/missing END)")
                cur = None
            s = res.suites.get(name)
            if s is None:
                s = res.suites[name] = Suite(name)
            elif s.begun:
                s.problems.append(f"line {lineno}: duplicate BEGIN")
            s.begun = True
            if not s.ended:
                cur = name
            else:
                s.problems.append(f"line {lineno}: BEGIN after END")
                cur = name
        elif verb in ("PASS", "FAIL", "SKIP"):
            if len(parts) < 3 or not parts[2]:
                bad(f"malformed {verb}"); continue
            case = parts[2]
            reason = " ".join(parts[3:])
            if cur is None:
                bad(f"{verb} outside any suite"); continue
            s = res.suites[cur]
            if not case.startswith(cur + ".") or len(case) == len(cur) + 1:
                s.problems.append(f"line {lineno}: case id {case!r} does not match open suite {cur!r}")
                continue
            if case in s._cases:
                s.problems.append(f"line {lineno}: duplicate result for {case}")
                continue
            s._cases[case] = (verb, reason)
        elif verb == "END":
            if len(parts) != 6 or not parts[2]:
                bad("malformed END"); continue
            name = parts[2]
            counts = {}
            for tok in parts[3:]:
                m = _COUNT_RE.match(tok)
                if not m or m.group(1) in counts:
                    counts = None; break
                counts[m.group(1)] = int(m.group(2))
            if counts is None or set(counts) != {"pass", "fail", "skip"}:
                bad("malformed END counts (need pass= fail= skip= once each)"); continue
            s = res.suites.get(name)
            if s is None:
                s = res.suites[name] = Suite(name)  # END without BEGIN, flagged in all_problems
            if cur is not None and cur != name:
                res.suites[cur].problems.append(f"line {lineno}: END {name} while {cur} open")
                cur = None
            if s.ended:
                s.problems.append(f"line {lineno}: duplicate END")
                continue
            s.ended = True
            s.end_counts = counts
            for k in ("pass", "fail", "skip"):
                if counts[k] != s.seen(k.upper()):
                    s.problems.append(f"END {k}={counts[k]} but saw {s.seen(k.upper())} {k.upper()} lines")
            if cur == name:
                cur = None
        else:
            bad("unknown marker verb")
    if expect_suites:
        for name in expect_suites:
            s = res.suites.get(name)
            if s is None:
                res.problems.append(f"expected suite {name!r} never appeared")
    if not res.suites and not res.problems:
        res.problems.append("no AXV-TEST suites found in serial output")
    # fold derived per-suite problems into the verdict
    for s in res.suites.values():
        if s.begun and not s.ended and "missing END" not in " ".join(s.problems):
            s.problems.append("missing END (crash, hang or timeout)")
        if s.ended and not s.begun:
            s.problems.append("END without BEGIN")
    return res


def judge(text, expect_suites=None, expect_banner=None):
    """One-call verdict for the entry point.

    expect_banner: optional substring that must appear somewhere in the serial
    output (e.g. a kernel boot banner). Returns a JSON-serialisable dict:
    {"ok": bool, "reasons": [str], "banner_seen": bool|None, "result": Result.to_dict()}.
    ok is True only if every suite passes, all expect_suites appeared, and the banner (if any) was seen.
    """
    if isinstance(text, (bytes, bytearray)):
        text = bytes(text).decode("utf-8", errors="replace")
    res = parse(text, expect_suites)
    reasons = res.all_problems()
    banner_seen = None
    if expect_banner:
        banner_seen = expect_banner in clean_text(text)
        if not banner_seen:
            reasons.append(f"expected banner {expect_banner!r} not found")
    ok = res.ok and banner_seen is not False
    return {"ok": ok, "reasons": reasons, "banner_seen": banner_seen, "result": res.to_dict()}


def main(argv=None):
    ap = argparse.ArgumentParser(description="Judge an Axiovarn serial log from AXV-TEST markers.")
    ap.add_argument("log")
    ap.add_argument("--json", action="store_true", help="print machine-readable result")
    ap.add_argument("--expect", action="append", default=[], metavar="SUITE", help="suite that must appear (repeatable)")
    a = ap.parse_args(argv)
    try:
        with open(a.log, "rb") as f:
            data = f.read()
    except OSError as e:
        print(f"axv_parse: cannot read {a.log}: {e}", file=sys.stderr)
        return 2
    res = parse(data, a.expect)
    if a.json:
        print(json.dumps(res.to_dict(), indent=2))
    else:
        for s in res.suites.values():
            print(f"{'PASS' if s.ok else 'FAIL'} {s.name} pass={s.seen('PASS')} fail={s.seen('FAIL')} skip={s.seen('SKIP')}")
        for p in res.problems:
            print(f"problem: {p}")
        for s in res.suites.values():
            for p in s.problems:
                print(f"problem: suite {s.name}: {p}")
        for s in res.suites.values():
            for c in s.cases:
                if c["status"] == "FAIL":
                    print(f"failed: {c['name']} {c['reason']}")
        print("RESULT: " + ("OK" if res.ok else "NOT OK"))
    return 0 if res.ok else 1


if __name__ == "__main__":
    sys.exit(main())
