#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""lint_dumpable.py - keep tests from leaving core dumps (systemd-coredump, desktop popups).

Usage: lint_dumpable.py [--info] [--json] [PATH...]
PATH is a file or directory; default tests/ scripts/ tools/ under the current directory.
Exit status 0 clean, 1 findings, 2 usage error. INFO lines never change the status.

Lesson (2026-11-28): a wrapper that sets PR_SET_DUMPABLE 0 and then execs does NOT help
(execve resets it), `ulimit -c 0` does not stop the journal entry or the popup. Only the
crashing program calling prctl(PR_SET_DUMPABLE, 0) itself, before main, works.

Rules:
  DUMP_TRIGGER     a deliberate crash: `kill -SEGV|-ABRT|-BUS|-FPE|-ILL|-11|-6` (or kill -s),
                   C raise(SIGSEGV...), kill(.., SIGSEGV...), abort(), __builtin_trap(),
                   `*(volatile int *)0 = ...`, Python os.abort() or os.kill/signal with
                   SIGSEGV/SIGABRT/SIGBUS/SIGFPE/SIGILL. In C a trigger is accepted when a source
                   of the same test (same directory, or a local header it includes, one level)
                   contains PR_SET_DUMPABLE; in sh/py there is no such escape: use SIGUSR1/TERM/KILL.
  SAN_NO_DUMPABLE  a build with -fsanitize=address|thread|undefined whose linked sources
                   (the .c files on the command line / in the same directory, plus local
                   headers they include) contain no PR_SET_DUMPABLE: a sanitizer abort dumps core.
  SUPPRESS_REASON  `axv-lint: allow` without a reason.
  INFO (not a failure, with --info): hosted C programs with main() and no PR_SET_DUMPABLE;
       DIR_ONLY = a trigger/sanitizer build covered only because a sibling source in the same
       directory has the constructor (not proven to be linked into the same binary).
Suppression: `# axv-lint: allow <reason>` (sh/py/make) or `/* axv-lint: allow <reason> */`
(C) on the line or the line above. Comments and string-only mentions are not triggers.
"""
import argparse
import json
import os
import re
import sys

SKIP_DIRS = {".git", ".worktrees", "build", "third_party", "__pycache__", "node_modules",
             "lint_fixtures", ".cache", "out"}
ALLOW_RE = re.compile(r"(?:#|//|/\*)\s*axv-lint:\s*allow\b(.*?)(?:\*/)?\s*$")
SIGS = r"(?:SIG)?(?:SEGV|ABRT|BUS|FPE|ILL|QUIT|SYS|TRAP|XCPU|XFSZ)"
NUMS = r"(?:3|4|5|6|7|8|11|24|25|31)"
SH_KILL = re.compile(r"\b(?:p?kill|killall)\s+(?:-s\s+|-n\s+|-)(?:%s|%s)\b" % (SIGS, NUMS))
C_TRIGGERS = [
    (re.compile(r"\babort\s*\(\s*\)"), "abort()"),
    (re.compile(r"\braise\s*\(\s*SIG(?:SEGV|ABRT|BUS|FPE|ILL|QUIT|SYS|TRAP)\b"), "raise(SIG...)"),
    (re.compile(r"\bkill\s*\([^;)]*SIG(?:SEGV|ABRT|BUS|FPE|ILL|QUIT|SYS|TRAP)\b"), "kill(.., SIG...)"),
    (re.compile(r"__builtin_trap\s*\("), "__builtin_trap()"),
    (re.compile(r"\*\s*\(\s*(?:volatile\s+)?[A-Za-z_][\w\s]*\*\s*\)\s*0\s*[=;]"), "null pointer write"),
    (re.compile(r"\(\s*\*\s*\(\s*void\s*\(\s*\*\s*\)\s*\(\s*void\s*\)\s*\)\s*0\s*\)\s*\("), "call through null"),
]
PY_SIGS = {"SIGSEGV", "SIGABRT", "SIGBUS", "SIGFPE", "SIGILL", "SIGQUIT", "SIGSYS", "SIGTRAP"}
SAN_RE = re.compile(r"-fsanitize=[A-Za-z,_-]*(?:address|thread|undefined|memory|leak)")


class Finding:
    def __init__(self, path, line, rule, msg):
        self.path, self.line, self.rule, self.msg = path, line, rule, msg

    def text(self):
        return "%s:%d: %s: %s" % (self.path, self.line, self.rule, self.msg)

    def __repr__(self):
        return self.text()


def strip_c(text):
    """Blank out C comments and string/char literals, keeping line structure."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        elif text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            out.append(c + " " * max(0, j - i - 1) + (c if j < n and text[j] == c else ""))
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def strip_shell(line):
    """Drop a trailing comment (an unquoted #) and quoted payloads' content is kept
    (a `kill -SEGV` inside quotes passed to sh -c is still a trigger)."""
    q, out = "", []
    for i, c in enumerate(line):
        if q:
            if c == q:
                q = ""
        elif c in "\"'":
            q = c
        elif c == "#" and (i == 0 or line[i - 1] in " \t;&|("):
            break
        out.append(c)
    return "".join(out)


def allow_for(raw_lines, lineno):
    """(marker, reason) on the line or the comment line above (1-based)."""
    for ln in (lineno, lineno - 1):
        if 1 <= ln <= len(raw_lines):
            m = ALLOW_RE.search(raw_lines[ln - 1])
            if m:
                return True, m.group(1).strip()
    return False, ""


def _includes(text):
    return re.findall(r'^\s*#\s*include\s+"([^"]+)"', text, re.M)


def has_dumpable(path, cache, repo_root, depth=1):
    """PR_SET_DUMPABLE in this file or a local header it includes (one level)."""
    key = (path, depth)
    if key in cache:
        return cache[key]
    cache[key] = False
    try:
        with open(path, "r", errors="replace") as f:
            t = f.read()
    except OSError:
        return False
    ok = "PR_SET_DUMPABLE" in strip_c(t)
    if not ok and depth > 0:
        base = os.path.dirname(path)
        for inc in _includes(t):
            for d in (base, os.path.join(repo_root, "kernel", "include"), repo_root):
                p = os.path.join(d, inc)
                if os.path.isfile(p) and has_dumpable(p, cache, repo_root, depth - 1):
                    ok = True
                    break
            if ok:
                break
    cache[key] = ok
    return ok


def dir_has_dumpable(d, cache, repo_root):
    try:
        names = sorted(os.listdir(d))
    except OSError:
        return False
    return any(has_dumpable(os.path.join(d, n), cache, repo_root)
               for n in names if n.endswith((".c", ".h")))


def lint_c(text, path, repo_root, cache):
    findings, info = [], []
    code = strip_c(text)
    raw = text.split("\n")
    covered = "PR_SET_DUMPABLE" in code or has_dumpable(path, cache, repo_root)
    dir_cov = (not covered) and dir_has_dumpable(os.path.dirname(path) or ".", cache, repo_root)
    for no, ln in enumerate(code.split("\n"), 1):
        for rx, what in C_TRIGGERS:
            if rx.search(ln):
                marker, reason = allow_for(raw, no)
                if marker and reason:
                    continue
                if marker:
                    findings.append(Finding(path, no, "SUPPRESS_REASON",
                                            "`axv-lint: allow` needs a reason"))
                if covered:
                    continue
                if dir_cov:
                    info.append(Finding(path, no, "DIR_ONLY",
                                        "%s: no PR_SET_DUMPABLE in this file or its local headers, "
                                        "only a sibling source has it (directory heuristic: is this "
                                        "file linked into a test that has the constructor?)" % what))
                    continue
                findings.append(Finding(path, no, "DUMP_TRIGGER",
                                        "%s in a test with no PR_SET_DUMPABLE in its sources "
                                        "(prctl(PR_SET_DUMPABLE,0) in a constructor/main start)" % what))
    m = re.search(r"^\s*(?:int|static\s+int)\s+main\s*\(", code, re.M)
    if m and not covered and not dir_cov and re.search(r"#\s*include\s*<(?:stdio|stdlib|string|assert)\.h>", text):
        info.append(Finding(path, code[:m.start()].count("\n") + 1, "INFO",
                            "hosted test program without PR_SET_DUMPABLE"))
    return findings, info


def lint_shell_like(text, path, repo_root, cache, kind):
    """sh, make, py-embedded commands: crash signals via kill, sanitizer builds."""
    findings, info = [], []
    raw = text.split("\n")
    # join continuations for sanitizer-build analysis
    logical, i = [], 0
    while i < len(raw):
        start, buf = i, raw[i]
        while buf.rstrip().endswith("\\") and i + 1 < len(raw):
            i += 1
            buf = buf.rstrip()[:-1] + " " + raw[i]
        logical.append((start + 1, buf))
        i += 1
    in_heredoc = ""
    for no, buf in logical:
        if in_heredoc:
            if buf.strip() == in_heredoc:
                in_heredoc = ""
            continue
        m = re.search(r"<<-?\s*['\"]?([A-Za-z_]\w*)['\"]?", buf)
        code = strip_shell(buf) if kind != "py" else buf
        if SH_KILL.search(code) and not re.match(r"\s*(echo|printf)\b", code):
            marker, reason = allow_for(raw, no)
            if marker and reason:
                pass
            else:
                if marker:
                    findings.append(Finding(path, no, "SUPPRESS_REASON",
                                            "`axv-lint: allow` needs a reason"))
                findings.append(Finding(path, no, "DUMP_TRIGGER",
                                        "deliberate crash signal via kill: use SIGUSR1/SIGTERM/SIGKILL "
                                        "(a core-dumping signal makes systemd-coredump raise a popup)"))
        if SAN_RE.search(code) and not re.match(r"\s*(echo|printf)\b", code):
            marker, reason = allow_for(raw, no)
            if marker and reason:
                pass
            else:
                srcs = [t for t in re.findall(r"[\w$./{}-]+\.c\b", code)]
                base = os.path.dirname(path) or "."
                covered = False
                resolved = 0
                for s_ in srcs:
                    if "$" in s_:
                        s_ = re.sub(r"\$\{?[A-Za-z_]\w*\}?/?", "", s_)
                    for d in (base, repo_root, os.getcwd()):
                        p = os.path.join(d, s_)
                        if os.path.isfile(p):
                            resolved += 1
                            if has_dumpable(p, cache, repo_root):
                                covered = True
                            break
                if not covered and resolved == 0 and dir_has_dumpable(base, cache, repo_root):
                    info.append(Finding(path, no, "DIR_ONLY",
                                        "sanitizer build whose sources could not be resolved; only the "
                                        "directory heuristic found PR_SET_DUMPABLE next to it"))
                    covered = True
                if not covered:
                    if marker:
                        findings.append(Finding(path, no, "SUPPRESS_REASON",
                                                "`axv-lint: allow` needs a reason"))
                    findings.append(Finding(path, no, "SAN_NO_DUMPABLE",
                                            "sanitizer build and no PR_SET_DUMPABLE in the linked "
                                            "sources: a sanitizer abort leaves a core dump"))
        if m and "<<<" not in buf:
            in_heredoc = m.group(1)
    return findings, info


def lint_python(text, path, repo_root=".", cache=None):
    import ast
    cache = {} if cache is None else cache
    findings = []
    raw = text.split("\n")
    try:
        tree = ast.parse(text)
    except SyntaxError:
        return findings
    seen = set()
    docstrings = set()
    for n in ast.walk(tree):
        if isinstance(n, (ast.Module, ast.FunctionDef, ast.ClassDef, ast.AsyncFunctionDef)) and \
                n.body and isinstance(n.body[0], ast.Expr) and \
                isinstance(n.body[0].value, ast.Constant):
            docstrings.add(id(n.body[0].value))
    base = os.path.dirname(path) or "."
    for n in ast.walk(tree):
        if isinstance(n, ast.Constant) and isinstance(n.value, str) and id(n) not in docstrings \
                and SAN_RE.search(n.value) and (n.lineno, "san") not in seen:
            seen.add((n.lineno, "san"))
            marker, reason = allow_for(raw, n.lineno)
            if not (marker and reason) and not dir_has_dumpable(base, cache, repo_root):
                if marker:
                    findings.append(Finding(path, n.lineno, "SUPPRESS_REASON",
                                            "`axv-lint: allow` needs a reason"))
                findings.append(Finding(path, n.lineno, "SAN_NO_DUMPABLE",
                                        "sanitizer build and no PR_SET_DUMPABLE in the sources next "
                                        "to this test: a sanitizer abort leaves a core dump"))
        what = None
        if isinstance(n, ast.Call):
            f = n.func
            name = f.attr if isinstance(f, ast.Attribute) else getattr(f, "id", "")
            if name == "abort" and isinstance(f, ast.Attribute) and getattr(f.value, "id", "") == "os":
                what = "os.abort()"
            elif name in ("kill", "killpg", "raise_signal", "pthread_kill", "send_signal"):
                for a in list(n.args) + [k.value for k in n.keywords]:
                    for sub in ast.walk(a):
                        if (isinstance(sub, ast.Attribute) and sub.attr in PY_SIGS) or \
                                (isinstance(sub, ast.Name) and sub.id in PY_SIGS):
                            what = "%s(..%s..)" % (name, getattr(sub, "attr", getattr(sub, "id", "")))
            for a in n.args:  # shell strings: a kill of a core-dumping signal
                if isinstance(a, ast.Constant) and isinstance(a.value, str) and SH_KILL.search(a.value):
                    what = "kill of a core-dumping signal in a shell string"
                elif isinstance(a, (ast.List, ast.Tuple)):
                    for el in a.elts:
                        if isinstance(el, ast.Constant) and isinstance(el.value, str) and \
                                SH_KILL.search(el.value):
                            what = "kill of a core-dumping signal in a shell string"
        if what and (n.lineno, what) not in seen:
            seen.add((n.lineno, what))
            marker, reason = allow_for(raw, n.lineno)
            if marker and reason:
                continue
            if marker:
                findings.append(Finding(path, n.lineno, "SUPPRESS_REASON",
                                        "`axv-lint: allow` needs a reason"))
            findings.append(Finding(path, n.lineno, "DUMP_TRIGGER",
                                    "%s: use SIGUSR1/SIGTERM/SIGKILL, never a core-dumping signal" % what))
    return findings


def classify(path):
    base = os.path.basename(path)
    if base.endswith(".fixture"):
        base = base[:-len(".fixture")]
    if base.endswith((".c", ".h")):
        return "c"
    if base.endswith((".sh", ".bash")):
        return "sh"
    if base.endswith(".py"):
        return "py"
    if base.endswith((".mk", ".mak")) or base in ("Makefile", "GNUmakefile", "makefile"):
        return "make"
    try:
        with open(path, "rb") as f:
            head = f.read(80)
    except OSError:
        return ""
    if head.startswith(b"#!"):
        line = head.split(b"\n", 1)[0]
        if re.search(rb"\b(ba|da|k|z|)sh\b", line):
            return "sh"
        if b"python" in line:
            return "py"
    return ""


def lint_text(text, kind, path="<text>", repo_root=".", cache=None):
    """(findings, info) for source text of kind c/sh/make/py."""
    cache = {} if cache is None else cache
    if kind == "c":
        return lint_c(text, path, repo_root, cache)
    if kind == "py":
        return lint_python(text, path, repo_root, cache), []
    return lint_shell_like(text, path, repo_root, cache, kind)


def repo_root_of(start):
    d = os.path.abspath(start)
    while True:
        if os.path.exists(os.path.join(d, ".git")) or (
                os.path.isdir(os.path.join(d, "tests")) and os.path.isdir(os.path.join(d, "kernel"))):
            return d
        nd = os.path.dirname(d)
        if nd == d:
            return os.path.abspath(start)
        d = nd


def walk(paths):
    for p in paths:
        if os.path.isfile(p):
            yield p
            continue
        for root, dirs, files in os.walk(p):
            dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS)
            for fn in sorted(files):
                full = os.path.join(root, fn)
                if os.path.islink(full) or fn.endswith(".fixture") or \
                        "lint_fixtures" in full.split(os.sep):
                    continue
                if classify(full):
                    yield full


def main(argv=None):
    ap = argparse.ArgumentParser(prog="lint_dumpable.py", description=__doc__.split("\n\n")[0])
    ap.add_argument("paths", nargs="*")
    ap.add_argument("--info", action="store_true", help="also print INFO lines")
    ap.add_argument("--json", action="store_true")
    a = ap.parse_args(argv)
    paths = a.paths or [p for p in ("tests", "scripts", "tools") if os.path.isdir(p)]
    if not paths:
        print("lint_dumpable: nothing to scan", file=sys.stderr)
        return 2
    for p in paths:
        if not os.path.exists(p):
            print("lint_dumpable: no such path: %s" % p, file=sys.stderr)
            return 2
    root = repo_root_of(paths[0] if os.path.isdir(paths[0]) else os.path.dirname(paths[0]) or ".")
    cache, findings, info, n = {}, [], [], 0
    for f in walk(paths):
        kind = classify(f)
        try:
            with open(f, "r", errors="replace") as fh:
                text = fh.read()
        except OSError:
            continue
        n += 1
        fi, inf = lint_text(text, kind, f, root, cache)
        findings += fi
        info += inf
    if a.json:
        print(json.dumps({"files": n, "findings": [f.__dict__ for f in findings],
                          "info": [f.__dict__ for f in info]}, indent=2))
    else:
        for f in sorted(findings, key=lambda f: (f.path, f.line, f.rule)):
            print(f.text())
        if a.info:
            for f in sorted(info, key=lambda f: (f.path, f.line)):
                print(f.text())
        print("lint_dumpable: %d files, %d findings, %d info" % (n, len(findings), len(info)),
              file=sys.stderr)
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
