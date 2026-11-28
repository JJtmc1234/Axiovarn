#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""lint_runners.py - fail unless every script that launches QEMU fails closed.

Usage:
  lint_runners.py [--list] [--json] [--fixtures] [PATH...]

PATH is a file or a directory (walked). With no PATH the repo's tests/, scripts/,
tools/, make/ and top-level Makefile are scanned (relative to the current directory).
Files are classified by name/shebang: shell (.sh .bash, sh/bash shebang), Makefiles
(Makefile, *.mk), Python (.py). Names ending in .fixture are read as their inner
type, but only when named explicitly or with --fixtures (lint_fixtures/ is never
walked). Exit status: 0 clean, 1 findings (file:line: RULE: reason), 2 usage error.
--list prints every detected launch site with its verdict, not only the findings.

What counts as a launch: a command that starts qemu-system-* (literally, or through a
variable/array assigned from it, or `timeout ... "$QEMU"`), or a known wrapper
(scripts/run-qemu.sh, tests/boot/run.sh, supervise.py, axv-test; findings there are
marked "via wrapper"). Probes are not launches: command -v/which/type, --version/-help,
echo/printf/grep arguments, comments, heredoc bodies, quoted text.

Rules (the point: a log that says pass must never turn into a pass when QEMU
exited 35, crashed or was killed - the syscall-ring3 false-PASS lesson):
  MASKED           launch followed by `|| true`, `|| :`, `|| exit 0`, `|| echo ...`,
                   `; true`, a make `-` recipe prefix: the exit status is thrown away.
  PIPE             `launch | tee/grep/cat ...` without `set -o pipefail` or PIPESTATUS.
  UNCHECKED        status neither captured (`rc=$?`, `|| rc=$?`), nor tested
                   (`if launch`, `launch && ...`), nor inherited (exec, last command of
                   the script/function, errexit). Background launches need a checked wait.
  RC_NOT_COMPARED  status captured but only echoed, never compared/returned/used.
  NOREBOOT_ONLY    -no-reboot with no isa-debug-exit and no log verdict: rc 0 would be
                   a triple fault or a reset as often as a pass.
  LOG_ONLY         isa-debug-exit in play, verdict taken from the serial log, and the
                   exit status never compared with 33/35.
  SUPPRESS_REASON  `# axv-lint: allow` with no reason (and it suppresses nothing).
  PY_UNCHECKED     python: subprocess/os.system result never checked (no check=True,
                   no returncode comparison, bare os.system/call, Popen never waited).
  PY_MASKED        python: check=True/check_call swallowed by except ...: pass.
Suppression: `# axv-lint: allow <reason>` on the launch line (any physical line of it)
or on the comment line directly above. The reason is mandatory.

Limits (heuristics, on purpose conservative towards reporting): no real shell parser;
functions are not followed (a wrapper function that hides the launch is not seen), the
`$(call macro,...)` delegation in make is not analysed, and a status passed to another
function counts as used.
"""
import argparse
import ast
import json
import os
import re
import sys
from dataclasses import dataclass, field

QEMU_RE = re.compile(r"^(?:.*/)?qemu-system-[A-Za-z0-9_.+-]+$")
WRAPPER_BASENAMES = ("run-qemu.sh", "supervise.py", "axv-test")
WRAPPER_PATH_RE = re.compile(r"(^|/)tests/boot/run\.sh$|(^|/)boot/run\.sh$")
SKIP_DIRS = {".git", ".worktrees", "build", "third_party", "__pycache__", "node_modules",
             "lint_fixtures", ".cache", "out"}
ALLOW_RE = re.compile(r"#\s*axv-lint:\s*allow\b(.*)$")


@dataclass
class Finding:
    path: str
    line: int
    rule: str
    msg: str
    via_wrapper: bool = False
    suppressed: str = ""

    def text(self):
        s = "%s:%d: %s: %s%s" % (self.path, self.line, self.rule, self.msg,
                                 " [via wrapper]" if self.via_wrapper else "")
        if self.suppressed:
            s += " [suppressed: %s]" % self.suppressed
        return s


@dataclass
class Site:
    path: str
    line: int
    kind: str  # "qemu" or "wrapper"
    findings: list = field(default_factory=list)


# --------------------------------------------------------------------------- shell


def _quote_open(buf):
    """True if buf ends inside a '...' or "..." string (comments ignored)."""
    q, i, n = "", 0, len(buf)
    while i < n:
        c = buf[i]
        if q == "'":
            if c == "'":
                q = ""
        elif q == '"':
            if c == "\\":
                i += 1
            elif c == '"':
                q = ""
        else:
            if c == "\\":
                i += 1
            elif c in "'\"":
                q = c
            elif c == "#" and (i == 0 or buf[i - 1] in " \t;&|("):
                break
        i += 1
    return bool(q)


def _logical_lines(text):
    """[(first_lineno, last_lineno, text)] with continuations joined and heredoc
    bodies removed."""
    raw = text.split("\n")
    out, i, n = [], 0, len(raw)
    here_re = re.compile(r"<<-?\s*(['\"]?)([A-Za-z_][A-Za-z0-9_]*)\1")
    while i < n:
        start, buf = i, raw[i]
        while buf.endswith("\\") and i + 1 < n and not buf.lstrip().startswith("#"):
            i += 1
            buf = buf[:-1] + " " + raw[i]
        while _quote_open(buf) and i + 1 < n:
            i += 1
            buf = buf + "\n" + raw[i]
            while buf.endswith("\\") and i + 1 < n:
                i += 1
                buf = buf[:-1] + " " + raw[i]
        out.append((start + 1, i + 1, buf))
        m = here_re.search(buf) if "<<" in buf else None
        if m and "<<<" not in buf:
            tag = m.group(2)
            i += 1
            while i < n and raw[i].strip() != tag and raw[i].strip("\t") != tag:
                i += 1
        i += 1
    return out


def _tokenize(s):
    """Shell-ish tokens: ('w', text) words (quotes removed, $-forms kept), ('op', op),
    ('arr', name, [words]) for name=( ... ). Comments are dropped."""
    toks, i, n = [], 0, len(s)
    cur, have = [], False

    def flush():
        nonlocal cur, have
        if have:
            toks.append(("w", "".join(cur)))
        cur, have = [], False

    while i < n:
        c = s[i]
        if c in " \t":
            flush()
            i += 1
        elif c == "#" and not have:
            break
        elif c == "\\" and i + 1 < n:
            cur.append(s[i + 1])
            have = True
            i += 2
        elif c == "'":
            j = s.find("'", i + 1)
            j = n if j < 0 else j
            cur.append(s[i + 1:j])
            have = True
            i = j + 1
        elif c == '"':
            j, buf = i + 1, []
            while j < n and s[j] != '"':
                if s[j] == "\\" and j + 1 < n:
                    buf.append(s[j + 1])
                    j += 2
                else:
                    buf.append(s[j])
                    j += 1
            cur.append("".join(buf))
            have = True
            i = j + 1
        elif c == "$" and s.startswith("$((", i):
            depth, j = 0, i
            while j < n:
                if s.startswith("((", j):
                    depth += 1
                    j += 2
                elif s.startswith("))", j):
                    depth -= 1
                    j += 2
                    if depth == 0:
                        break
                else:
                    j += 1
            cur.append(s[i:j])
            have = True
            i = j
        elif c == "$" and s.startswith("$(", i):
            flush()
            toks.append(("op", "$("))
            i += 2
        elif c == "`":
            flush()
            toks.append(("op", "$("))
            j = s.find("`", i + 1)
            inner = s[i + 1:(n if j < 0 else j)]
            toks.extend(_tokenize(inner))
            toks.append(("op", ")"))
            i = n if j < 0 else j + 1
        elif c == "(" and have and cur and cur[-1].endswith(("=", "+=")) and \
                re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*\+?=", "".join(cur)):
            name = "".join(cur).rstrip("+=")
            j, depth = i + 1, 1
            while j < n and depth:
                if s[j] == "(":
                    depth += 1
                elif s[j] == ")":
                    depth -= 1
                j += 1
            inner = s[i + 1:j - 1]
            words = [t[1] for t in _tokenize(inner) if t[0] == "w"]
            cur, have = [], False
            toks.append(("arr", name, words))
            i = j
        elif c in "|&;()" or (c in "{}" and not have and (i + 1 >= n or s[i + 1] in " \t;")):
            if c == "&" and ((i > 0 and s[i - 1] in "<>") or (i + 1 < n and s[i + 1] == ">")):
                cur.append(c)
                have = True
                i += 1
                continue
            flush()
            two = s[i:i + 2]
            if two in ("||", "&&", "|&", ";;"):
                toks.append(("op", two))
                i += 2
            else:
                toks.append(("op", c))
                i += 1
        else:
            cur.append(c)
            have = True
            i += 1
    flush()
    return toks


@dataclass
class Cmd:
    words: list
    lineno: int
    end_lineno: int
    prev_op: str = ""
    next_op: str = ""
    subst: bool = False  # inside $( ... )
    arr: tuple = ()


def _statements(text):
    """Flat list of simple commands in file order with their connecting operators."""
    cmds = []
    for first, last, line in _logical_lines(text):
        toks = _tokenize(line)
        words, prev_op = [], ""
        subst_stack = []

        def emit(next_op, words_=None):
            nonlocal words, prev_op
            w = words if words_ is None else words_
            if w:
                cmds.append(Cmd(w, first, last, prev_op, next_op, bool(subst_stack)))
            words = []
            prev_op = next_op

        for t in toks:
            if t[0] == "w":
                words.append(t[1])
            elif t[0] == "arr":
                cmds.append(Cmd(words + [t[1] + "=("], first, last, prev_op, "", bool(subst_stack),
                                arr=(t[1], t[2])))
                words = []
            else:
                op = t[1]
                if op == "$(":
                    subst_stack.append(1)
                    # `x=$(` : keep the assignment word as its own command so the
                    # capture logic sees the assignment
                    emit("$(")
                elif op == ")":
                    emit(")")
                    if subst_stack:
                        subst_stack.pop()
                elif op in ("(", "{", "}"):
                    emit(op)
                else:
                    emit(op)
        emit("")
    return cmds


def _strip_keywords(words):
    i = 0
    while i < len(words) and words[i] in ("if", "elif", "while", "until", "then", "else", "do",
                                           "!", "{", "(", "time"):
        i += 1
    return words[i:], i


def _basename(w):
    return w.rsplit("/", 1)[-1]


def _is_qemu_word(w, qvars):
    b = _basename(w)
    if QEMU_RE.match(w) or QEMU_RE.match(b):
        return True
    m = re.fullmatch(r"\$\{?([A-Za-z_][A-Za-z0-9_]*)(?:\[[@*]\])?\}?", w)
    if m and m.group(1) in qvars:
        return True
    m = re.fullmatch(r"\$\(([A-Za-z_][A-Za-z0-9_]*)\)", w)  # make $(QEMU)
    return bool(m and m.group(1) in qvars)


def _is_wrapper_word(w, wvars):
    if _basename(w) in WRAPPER_BASENAMES or WRAPPER_PATH_RE.search(w):
        return True
    m = re.fullmatch(r"\$\{?([A-Za-z_][A-Za-z0-9_]*)\}?", w)
    if m and m.group(1) in wvars:
        return True
    m = re.fullmatch(r"\$\(([A-Za-z_][A-Za-z0-9_]*)\)", w)
    return bool(m and m.group(1) in wvars)


def _collect_vars(cmds, text):
    """Names holding a qemu binary / qemu argv, and names holding a wrapper script."""
    qvars, wvars = set(), set()
    # make-style `NAME ?= value`
    for m in re.finditer(r"^\s*([A-Za-z_][A-Za-z0-9_]*)\s*[:?+]?=\s*(.*)$", text, re.M):
        if QEMU_RE.search(_basename(m.group(2).strip().split(" ")[0] if m.group(2).strip() else "")):
            qvars.add(m.group(1))
    changed = True
    while changed:
        changed = False
        for c in cmds:
            if c.arr:
                name, words = c.arr
                if words and (_is_qemu_word(words[0], qvars)) and name not in qvars:
                    qvars.add(name)
                    changed = True
                if words and _is_wrapper_word(words[0], wvars) and name not in wvars:
                    wvars.add(name)
                    changed = True
                continue
            for w in c.words:
                m = re.fullmatch(r"([A-Za-z_][A-Za-z0-9_]*)=(.*)", w, re.S)
                if not m or len(c.words) != 1 and c.words.index(w) != 0 and not all(
                        re.match(r"[A-Za-z_][A-Za-z0-9_]*=", x) for x in c.words[:c.words.index(w)]):
                    continue
                name, val = m.groups()
                val = re.sub(r"^\$\{[A-Za-z_][A-Za-z0-9_]*:?[-=]", "", val).rstrip("}")
                if (QEMU_RE.match(_basename(val)) or _is_qemu_word(val, qvars)) and name not in qvars:
                    qvars.add(name)
                    changed = True
                if (_basename(val) in WRAPPER_BASENAMES or WRAPPER_PATH_RE.search(val)) \
                        and name not in wvars:
                    wvars.add(name)
                    changed = True
    return qvars, wvars


def _passthrough_functions(text):
    """Names of shell functions in the file whose body forwards its arguments
    ("$@" / $*), i.e. wrappers like run_guarded() that exec what they are given."""
    out = set()
    lines = text.split("\n")
    for i, ln in enumerate(lines):
        m = re.match(r"\s*(?:function\s+)?([A-Za-z_][A-Za-z0-9_]*)\s*\(\)\s*\{?", ln)
        if not m:
            continue
        body = [ln[m.end():]]
        if not ln.rstrip().endswith("}") or ln.count("{") > ln.count("}"):
            for nxt in lines[i + 1:i + 40]:
                body.append(nxt)
                if nxt.startswith("}"):
                    break
        joined = "\n".join(body)
        if re.search(r'(^|[\s;&|({])"\$@"\s*(&|;|\)|\}|$|\|\||>|2>)', joined, re.M):
            out.add(m.group(1))
    return out


def _command_words(words, funcs, qvars=frozenset(), wvars=frozenset()):
    """The words that make up the executed command: skip assignments and prefix
    commands (timeout/env/nice/...), return (index_of_command_word, words)."""
    i = 0
    while i < len(words) and re.match(r"[A-Za-z_][A-Za-z0-9_]*=", words[i]):
        i += 1
    while i < len(words):
        w = _basename(words[i])
        if w == "timeout":
            i += 1
            while i < len(words) and words[i].startswith("-"):
                i += 2 if words[i] in ("-k", "-s", "--signal", "--kill-after") else 1
            i += 1  # the duration
        elif w == "env":
            i += 1
            while i < len(words) and (words[i].startswith("-") or "=" in words[i].split("/")[0]):
                i += 1
        elif w in ("nice", "ionice", "chrt", "taskset"):
            i += 1
            while i < len(words) and (words[i].startswith("-") or re.fullmatch(r"[0-9,.-]+", words[i])):
                i += 2 if words[i] in ("-n", "-c", "-p") else 1
        elif w in ("exec", "setsid", "sudo", "stdbuf", "unbuffer", "time", "nohup", "command"):
            i += 1
            while w in ("stdbuf", "sudo") and i < len(words) and words[i].startswith("-"):
                i += 1
        elif w in funcs:
            i += 1
            # leading numeric/variable args of the wrapper (e.g. run_guarded "$TIMEOUT")
            while i < len(words) and (re.fullmatch(r"[0-9.]+|\$\{?[A-Za-z_]\w*\}?", words[i])) \
                    and not _is_qemu_word(words[i], qvars) and not _is_wrapper_word(words[i], wvars):
                i += 1
        else:
            break
    return i, words


def _launch_kind(cmd, qvars, wvars, funcs=frozenset()):
    """'qemu' | 'wrapper' | '' for a simple command."""
    words, _ = _strip_keywords(cmd.words)
    if not words or cmd.arr:
        return ""
    i, words = _command_words(words, funcs, qvars, wvars)
    if i >= len(words):
        return ""
    w = words[i]
    if any(x in ("--version", "-version", "-help", "--help", "-V") for x in words[i + 1:i + 3]):
        return ""
    if _is_qemu_word(w, qvars):
        return "qemu"
    if _is_wrapper_word(w, wvars):
        return "wrapper"
    return ""


def _shell_flags_before(cmds, upto):
    """(errexit, pipefail) in force before statement index upto (linear scan)."""
    errexit = pipefail = False
    for c in cmds[:upto]:
        w = c.words
        if not w or w[0] != "set":
            continue
        args, i = w[1:], 0
        while i < len(args):
            a = args[i]
            if re.fullmatch(r"[-+][A-Za-z]+", a):
                on = a[0] == "-"
                if "e" in a[1:]:
                    errexit = on
                if "o" in a[1:] and i + 1 < len(args):
                    opt = args[i + 1]
                    if opt == "pipefail":
                        pipefail = on
                    elif opt == "errexit":
                        errexit = on
                    i += 1
            i += 1
    return errexit, pipefail


def _is_tail(lines, end_lineno):
    """Next non-blank, non-comment source line is a lone `}` (function end) or EOF."""
    for ln in lines[end_lineno:]:
        t = ln.strip()
        if not t or t.startswith("#"):
            continue
        return t == "}"
    return True


def _next_cmd(cmds, idx):
    return cmds[idx + 1] if idx + 1 < len(cmds) else None


def _captures(cmd):
    """Variable name if cmd is `X=$?` / `X=$((...$?...))`, else ''."""
    for w in cmd.words:
        m = re.fullmatch(r"([A-Za-z_][A-Za-z0-9_]*)=(\$\?|\$\(\(.*\$\?.*\)\)|\"\$\?\")", w)
        if m:
            return m.group(1)
    return ""


def _mask_target(cmds, idx):
    """For `launch || X`: the words of X, else None."""
    c = cmds[idx]
    if c.next_op == "||":
        n = _next_cmd(cmds, idx)
        return n
    return None


def _is_mask(n, rest=()):
    """`|| X` throws the status away: X is true/:/exit 0/echo/printf/continue, unless the
    same group goes on to `exit N`/`return N` with N != 0 (`|| { echo failed; exit 1; }`)."""
    if n is None or not n.words:
        return False
    for r in rest:
        rw, _ = _strip_keywords(r.words)
        if rw and rw[0] in ("exit", "return") and len(rw) > 1 and rw[1] != "0":
            return False
    w, _ = _strip_keywords(n.words)
    if not w:
        return False
    if w[0] in ("true", ":", "continue"):
        return True
    if w[0] in ("exit", "return") and (len(w) == 1 or w[1] == "0"):
        return True
    if w[0] in ("echo", "printf"):
        return True
    return False


_USE_ECHO = ("echo", "printf", "logger", ":")


def _uses_of(cmds, start_idx, var):
    """(used_for_decision, any_use) over later statements."""
    pat = re.compile(r"\$\{?%s\}?(?![A-Za-z0-9_])" % re.escape(var))
    pat2 = re.compile(r"(?<![A-Za-z0-9_])%s(?![A-Za-z0-9_=])" % re.escape(var))  # (( rc == 33 ))
    decided = anyuse = False
    for c in cmds[start_idx + 1:]:
        w, _ = _strip_keywords(c.words)
        joined = " ".join(c.words)
        arith = c.prev_op == "(" and pat2.search(joined)
        if not (pat.search(joined) or (w and w[0] == "((" and pat2.search(joined)) or arith):
            continue
        anyuse = True
        if w and w[0] in _USE_ECHO:
            continue
        if re.match(r"[A-Za-z_][A-Za-z0-9_]*=", c.words[0]) and len(c.words) == 1 and \
                _basename(c.words[0].split("=", 1)[0]) == var:
            continue
        decided = True
    return decided, anyuse


def _file_facts(text):
    code = "\n".join(re.sub(r"(^|\s)#.*$", "", ln) for ln in text.split("\n"))
    debug_exit = bool(re.search(r"isa-debug-exit|--debug-exit|AXV_DEBUG_EXIT|debug_exit", code))
    log_judged = bool(re.search(
        r"(grep|rg|egrep|awk)\b[^\n|;]*(AXV-TEST|PASS|pass|END|banner|booted|panic|BANNER)|"
        r"(grep|rg|egrep)\s+(-[A-Za-z]*q[A-Za-z]*|--quiet)\b|axv_parse|axv-parse|check_serial|"
        r"\.read\(\)|read_text", code))
    cmp33 = False
    for ln in code.split("\n"):
        if re.search(r"(?<![0-9A-Za-z_.-])(33|35)(?![0-9A-Za-z_.-])", ln) and \
                not re.match(r"\s*(echo|printf|res\b)", ln) and \
                re.search(r"\[|case|\(\(|ok-codes|-eq|==|!=|exit|return|\)", ln):
            cmp33 = True
    return debug_exit, log_judged, cmp33


def _allow_for(lines, first, last):
    """(has_marker, reason) for a launch spanning physical lines first..last (1-based)."""
    cand = list(range(first, last + 1))
    if first - 2 >= 0 and lines[first - 2].lstrip().startswith("#"):
        cand.append(first - 1)
    for ln in cand:
        m = ALLOW_RE.search(lines[ln - 1])
        if m:
            return True, m.group(1).strip()
    return False, ""


def _make_to_shell(text):
    """Recipe lines of a makefile as shell text: $(VAR) -> ${VAR}, leading @ - + removed
    (the set of `-` lines is returned). Non-recipe lines are blanked so line numbers stay."""
    out, dashes = [], set()
    for no, ln in enumerate(text.split("\n"), 1):
        if ln.startswith("\t"):
            body = ln[1:]
            m = re.match(r"\s*([@+-]+)", body)
            if m:
                if "-" in m.group(1):
                    dashes.add(no)
                body = body[m.end():]
            body = re.sub(r"\$\(([A-Za-z_][A-Za-z0-9_]*)\)", r"${\1}", body)
            out.append(body.replace("$$", "$"))
        elif re.match(r"\s*[A-Za-z_][A-Za-z0-9_]*\s*[:?+]?=", ln):
            out.append(re.sub(r"\s*[:?+]?=\s*", "=", ln, count=1))  # QEMU ?= x -> QEMU=x
        else:
            out.append("")
    return "\n".join(out), dashes


def lint_shell(text, path="<text>", make=False):
    """Findings (and launch sites) for shell or make recipe text. Returns (sites)."""
    lines = text.split("\n")
    dash_lines = set()
    cmds_text = text
    if make:
        cmds_text, dash_lines = _make_to_shell(text)
    cmds = _statements(cmds_text)
    qvars, wvars = _collect_vars(cmds, cmds_text)
    funcs = _passthrough_functions(cmds_text)
    debug_exit, log_judged, cmp33 = _file_facts(text)
    has_pipefail_make = bool(re.search(r"pipefail", text)) if make else True
    sites = []
    recipe_lines = {no for no, ln in enumerate(lines, 1) if ln.startswith("\t")} if make else None
    for idx, c in enumerate(cmds):
        if make and c.lineno not in recipe_lines:
            continue  # variable assignments in a makefile are not launches
        kind = _launch_kind(c, qvars, wvars, funcs)
        if not kind:
            continue
        site = Site(path, c.lineno, kind)
        sites.append(site)
        found = []

        def add(rule, msg):
            found.append(Finding(path, c.lineno, rule, msg, via_wrapper=(kind == "wrapper")))

        words, _ = _strip_keywords(c.words)
        errexit, pipefail = _shell_flags_before(cmds, idx)
        is_exec = "exec" in [_basename(w) for w in words[:3]]
        in_condition = bool(c.words and c.words[0] in ("if", "elif", "while", "until", "!")) or \
            (c.prev_op in ("&&", "||"))
        # --- masked
        if make and c.lineno in dash_lines:
            add("MASKED", "make '-' recipe prefix ignores the launch's exit status")
        tgt = _mask_target(cmds, idx)
        group = [x for x in cmds[idx + 2:] if x.lineno == c.lineno] if tgt is not None else []
        if tgt is not None and _is_mask(tgt, group):
            add("MASKED", "`|| %s` throws away the exit status" % " ".join(tgt.words[:3]))
        nx = _next_cmd(cmds, idx)
        if c.next_op == ";" and nx is not None and nx.words and nx.words[0] in ("true", ":") \
                and len(nx.words) == 1:
            add("MASKED", "`; %s` after the launch masks its exit status" % nx.words[0])
        # --- pipe
        if c.next_op in ("|", "|&"):
            has_pstat = bool(re.search(r"PIPESTATUS", text))
            if not (pipefail or has_pstat or (make and has_pipefail_make)):
                add("PIPE", "launch piped without `set -o pipefail` or PIPESTATUS: the pipeline "
                    "status is the last command's, so a crashed/failed QEMU can read as success")
        # --- status handling
        masked_already = any(f.rule == "MASKED" for f in found)
        piped = c.next_op in ("|", "|&")
        handled = False
        captured = ""
        if is_exec:
            handled = True
        elif in_condition and not masked_already:
            handled = True
        elif c.next_op == "||" and not _is_mask(tgt, group):
            cap = _captures(tgt) if tgt is not None else ""
            handled = True  # `|| { ...; exit; }`, `|| die`, `|| rc=$?` all consume the status
            captured = cap
        elif c.next_op in ("&&",):
            handled = True
        elif piped:
            handled = True  # reported (or fine) under PIPE
        elif c.next_op == "&":
            # background: need `wait` later with capture/condition
            handled = False
            for j in range(idx + 1, len(cmds)):
                if _strip_keywords(cmds[j].words)[0][:1] == ["wait"]:
                    nxt = _next_cmd(cmds, j)
                    cap = _captures(nxt) if nxt is not None else ""
                    if cap or cmds[j].prev_op in ("&&", "||", "") and \
                            (cmds[j].next_op in ("||", "&&")) or \
                            (cmds[j].words[0] == "wait" and cmds[j - 1].words and
                             cmds[j - 1].words[0] in ("if", "!")):
                        handled, captured = True, cap
                        break
                    if re.search(r"=\$\(?\$?\?", " ".join(cmds[j].words)):
                        handled = True
                        break
            if not handled and not masked_already:
                add("UNCHECKED", "background launch without a `wait` whose status is captured or tested")
                handled = True
        else:
            # plain statement: errexit, tail position, or `X=$?` next
            cap = _captures(nx) if nx is not None else ""
            if not cap and nx is not None and _strip_keywords(nx.words)[0][:1] in (
                    ["else"], ["elif"], ["fi"], ["done"], ["esac"]) or \
                    (nx is not None and nx.words[:1] in (["else"], ["fi"], ["done"], ["esac"])):
                # launch ends a branch: `$?` after the closing fi/done is its status
                k = idx + 1
                while k < len(cmds) and cmds[k].words[:1] not in (["fi"], ["done"], ["esac"]):
                    k += 1
                after = cmds[k + 1] if k + 1 < len(cmds) else None
                cap = _captures(after) if after is not None else ""
            if cap:
                handled, captured = True, cap
            elif c.subst and c.next_op == ")":
                # `x=$(launch)` then maybe capture after the paren
                j = idx + 1
                while j < len(cmds) and cmds[j].words and cmds[j].next_op == ")":
                    j += 1
                nn = cmds[j + 1] if j + 1 < len(cmds) else None
                cap = _captures(nn) if nn is not None else ""
                handled, captured = bool(cap) or errexit, cap
            elif errexit or make:  # make stops the recipe on a non-zero status
                handled = True
            elif _is_tail(lines, c.end_lineno) or nx is None:
                handled = True  # last command: the script/function status is the launch's
            if not handled and not masked_already:
                # a following `echo "rc=$?"` style use
                if nx is not None and re.search(r"\$\?", " ".join(nx.words)) and \
                        nx.words and nx.words[0] in ("echo", "printf"):
                    add("RC_NOT_COMPARED", "`$?` only echoed after the launch, never compared")
                else:
                    add("UNCHECKED", "exit status of the launch is neither captured, tested "
                        "nor inherited (no `|| rc=$?`, `rc=$?`, `if`, errexit or exec)")
        if captured:
            decided, anyuse = _uses_of(cmds, idx, captured)
            if not decided:
                add("RC_NOT_COMPARED", "status saved in $%s but %s" % (
                    captured, "only echoed" if anyuse else "never used"))
        # --- semantic rules
        argv_text = " ".join(c.words)
        if "-no-reboot" in c.words or "-no-reboot" in argv_text:
            if not debug_exit and not log_judged and kind == "qemu":
                add("NOREBOOT_ONLY", "-no-reboot with no isa-debug-exit and no log verdict: exit "
                    "status 0 is a pass and a triple fault alike")
        wrapper_has_debug = kind == "wrapper" and _basename(words[0] if words else "") == "run-qemu.sh"
        if (debug_exit or wrapper_has_debug) and log_judged and not cmp33:
            add("LOG_ONLY", "isa-debug-exit is in play and the verdict is read from the log, but "
                "the exit status is never compared with 33/35")
        # --- suppression
        has, reason = _allow_for(lines, c.lineno, c.end_lineno)
        if has and not reason:
            site.findings.append(Finding(path, c.lineno, "SUPPRESS_REASON",
                                         "`# axv-lint: allow` needs a reason", kind == "wrapper"))
        for f in found:
            if has and reason:
                f.suppressed = reason
            site.findings.append(f)
        # de-duplicate identical (line, rule)
        seen, uniq = set(), []
        for f in site.findings:
            k = (f.line, f.rule, f.msg)
            if k not in seen:
                seen.add(k)
                uniq.append(f)
        site.findings = uniq
    return sites


# --------------------------------------------------------------------------- python

SUBPROC_FUNCS = {"run", "call", "check_call", "check_output", "Popen", "getoutput",
                 "getstatusoutput"}
OS_FUNCS = {"system", "popen"}


def _qemuish_expr(node, qnames):
    """kind ('qemu'/'wrapper'/'') of an argv/command expression."""
    if isinstance(node, ast.Constant) and isinstance(node.value, str):
        s = node.value.strip()
        first = s.split()[0] if s.split() else ""
        if QEMU_RE.match(first) or QEMU_RE.match(_basename(first)):
            return "qemu"
        if _basename(first) in WRAPPER_BASENAMES or WRAPPER_PATH_RE.search(first):
            return "wrapper"
        return ""
    if isinstance(node, ast.Name):
        return qnames.get(node.id, "")
    if isinstance(node, (ast.List, ast.Tuple)):
        if any(isinstance(el, ast.Constant) and el.value in ("--version", "-version", "-help",
                                                              "--help") for el in node.elts):
            return ""
        for el in node.elts[:6]:
            k = _qemuish_expr(el, qnames)
            if k:
                return k
        first = node.elts[0] if node.elts else None
        ident = first.attr if isinstance(first, ast.Attribute) else \
            first.id if isinstance(first, ast.Name) else ""
        if re.fullmatch(r"(?i)(qemu|qemu_?bin(ary)?|qemu_?path|qemu_?exe|args_?qemu)", ident):
            return "qemu"  # [args.qemu, ...] / [QEMU, ...]: a variable named for the binary
        return ""
    if isinstance(node, ast.JoinedStr) and node.values:
        return _qemuish_expr(node.values[0], qnames) if isinstance(node.values[0], ast.Constant) \
            else (_qemuish_expr(node.values[0].value, qnames)
                  if isinstance(node.values[0], ast.FormattedValue) else "")
    if isinstance(node, ast.BinOp):
        return _qemuish_expr(node.left, qnames) or _qemuish_expr(node.right, qnames)
    if isinstance(node, ast.Call):
        f = node.func
        name = f.attr if isinstance(f, ast.Attribute) else getattr(f, "id", "")
        if name in ("which", "get", "getenv"):
            for a in node.args:
                k = _qemuish_expr(a, qnames)
                if k:
                    return k
        if name in ("join", "str", "fspath", "Path", "format"):
            for a in node.args:
                k = _qemuish_expr(a, qnames)
                if k:
                    return k
            if isinstance(f, ast.Attribute):
                return _qemuish_expr(f.value, qnames)
    if isinstance(node, ast.Starred):
        return _qemuish_expr(node.value, qnames)
    return ""


class _PyVisitor(ast.NodeVisitor):
    def __init__(self, path, src_lines):
        self.path, self.lines = path, src_lines
        self.sites = []
        self.qnames = {}
        self.stack = []  # function nodes

    def _collect_names(self, tree):
        for _ in range(3):
            for n in ast.walk(tree):
                if isinstance(n, ast.Assign):
                    k = _qemuish_expr(n.value, self.qnames)
                    if k:
                        for t in n.targets:
                            if isinstance(t, ast.Name):
                                self.qnames[t.id] = k
                elif isinstance(n, ast.AnnAssign) and n.value is not None and \
                        isinstance(n.target, ast.Name):
                    k = _qemuish_expr(n.value, self.qnames)
                    if k:
                        self.qnames[n.target.id] = k

    def run(self, tree):
        self._collect_names(tree)
        self.parents = {}
        for n in ast.walk(tree):
            for ch in ast.iter_child_nodes(n):
                self.parents[ch] = n
        self.visit(tree)
        return self.sites

    # -- helpers
    def _scope(self, node):
        p = self.parents.get(node)
        while p is not None and not isinstance(p, (ast.FunctionDef, ast.AsyncFunctionDef,
                                                   ast.Module)):
            p = self.parents.get(p)
        return p

    def _in_swallowing_try(self, node):
        p = self.parents.get(node)
        child = node
        while p is not None and not isinstance(p, (ast.FunctionDef, ast.AsyncFunctionDef)):
            if isinstance(p, ast.Try) and child in p.body:
                for h in p.handlers:
                    body = h.body
                    if all(isinstance(s, (ast.Pass, ast.Continue)) or
                           (isinstance(s, ast.Expr) and isinstance(s.value, ast.Constant)) or
                           (isinstance(s, ast.Expr) and isinstance(s.value, ast.Call) and
                            getattr(s.value.func, "id", getattr(s.value.func, "attr", "")) in
                            ("print", "warn", "warning", "info", "debug")) for s in body):
                        return True
            child, p = p, self.parents.get(p)
        return False

    def _var_decided(self, scope, name, attr=None):
        """Is name (or name.attr) used in a way that decides something (not just printed)?"""
        decided = False
        for n in ast.walk(scope):
            hit = False
            if attr is None and isinstance(n, ast.Name) and n.id == name and \
                    isinstance(n.ctx, ast.Load):
                hit = True
            elif attr is not None and isinstance(n, ast.Attribute) and n.attr == attr and \
                    isinstance(n.value, ast.Name) and n.value.id == name:
                hit = True
            if not hit:
                continue
            p = self.parents.get(n)
            # climb through simple wrappers
            while isinstance(p, (ast.UnaryOp, ast.BoolOp, ast.BinOp)):
                p = self.parents.get(p)
            if isinstance(p, ast.FormattedValue) or isinstance(p, ast.JoinedStr):
                continue
            if isinstance(p, ast.Call) and getattr(p.func, "id", getattr(p.func, "attr", "")) in \
                    ("print", "warn", "warning", "info", "debug", "log", "write"):
                continue
            if isinstance(p, ast.Call) and n in p.args and \
                    getattr(p.func, "id", "") == "str":
                continue
            decided = True
        return decided

    def _flag(self, node, kind, rule, msg):
        site = Site(self.path, node.lineno, kind)
        f = Finding(self.path, node.lineno, rule, msg, via_wrapper=(kind == "wrapper"))
        has, reason = _allow_for(self.lines, node.lineno, getattr(node, "end_lineno", node.lineno))
        if has and not reason:
            site.findings.append(Finding(self.path, node.lineno, "SUPPRESS_REASON",
                                         "`# axv-lint: allow` needs a reason", kind == "wrapper"))
        if has and reason:
            f.suppressed = reason
        site.findings.append(f)
        return site

    def visit_Call(self, node):
        fn = node.func
        name = fn.attr if isinstance(fn, ast.Attribute) else getattr(fn, "id", "")
        mod = fn.value.id if isinstance(fn, ast.Attribute) and isinstance(fn.value, ast.Name) else ""
        is_sp = (mod == "subprocess" and name in SUBPROC_FUNCS) or \
                (mod == "" and name in ("check_call", "check_output", "Popen"))
        is_os = mod == "os" and name in OS_FUNCS
        if (is_sp or is_os) and node.args:
            kind = _qemuish_expr(node.args[0], self.qnames)
            shell_text = None
            if not kind and isinstance(node.args[0], ast.Constant) and \
                    isinstance(node.args[0].value, str) and "qemu" in node.args[0].value:
                shell_text = node.args[0].value
            if kind or shell_text:
                self._judge(node, name, mod, kind or "qemu")
            if isinstance(node.args[0], ast.Constant) and isinstance(node.args[0].value, str) \
                    and (kind or shell_text) and self.sites:
                # the command string goes through a shell: apply the shell rules to it too
                host = self.sites[-1]
                for st in lint_shell(node.args[0].value, self.path):
                    for f in st.findings:
                        if f.rule in ("MASKED", "PIPE"):
                            nf = Finding(self.path, node.lineno, f.rule, "(in the shell string) " + f.msg,
                                         via_wrapper=f.via_wrapper)
                            has, reason = _allow_for(self.lines, node.lineno,
                                                     getattr(node, "end_lineno", node.lineno))
                            if has and reason:
                                nf.suppressed = reason
                            host.findings.append(nf)
        self.generic_visit(node)

    def _judge(self, node, name, mod, kind):
        scope = self._scope(node)
        parent = self.parents.get(node)
        kw = {k.arg: k.value for k in node.keywords if k.arg}
        check_true = isinstance(kw.get("check"), ast.Constant) and kw["check"].value is True
        site = None
        # bound variable name, if any
        bound = None
        if isinstance(parent, ast.Assign) and len(parent.targets) == 1 and \
                isinstance(parent.targets[0], ast.Name):
            bound = parent.targets[0].id
        elif isinstance(parent, ast.withitem) and isinstance(parent.optional_vars, ast.Name):
            bound = parent.optional_vars.id
        returned = isinstance(parent, (ast.Return, ast.Yield, ast.keyword))
        passed = isinstance(parent, ast.Call)
        if returned or passed:
            self.sites.append(Site(self.path, node.lineno, kind))
            return
        if name == "check_call" or name == "check_output" or (name == "run" and check_true):
            if self._in_swallowing_try(node):
                site = self._flag(node, kind, "PY_MASKED",
                                  "failure of the checked launch is swallowed by an except block")
        elif name == "run" and isinstance(parent, ast.Attribute) and parent.attr == "returncode":
            pass  # run(...).returncode used inline
        elif name == "run":
            ok = bound is not None and (self._var_decided(scope, bound, "returncode") or
                                        self._var_decided_call(scope, bound, "check_returncode") or
                                        self._escapes(scope, bound))
            if not ok:
                site = self._flag(node, kind, "PY_UNCHECKED",
                                  "subprocess.run without check=True and its returncode is never "
                                  "compared")
        elif name == "call":
            if bound is None or not self._var_decided(scope, bound):
                site = self._flag(node, kind, "PY_UNCHECKED",
                                  "subprocess.call result is discarded or never compared")
        elif is_os_name(mod, name):
            if bound is None or not self._var_decided(scope, bound):
                site = self._flag(node, kind, "PY_UNCHECKED",
                                  "os.%s result is discarded or never compared" % name)
        elif name == "Popen":
            ok = False
            if bound is not None:
                if self._escapes(scope, bound):
                    self.sites.append(Site(self.path, node.lineno, kind))
                    return
                ok = self._var_decided(scope, bound, "returncode") or \
                    self._wait_decided(scope, bound)
            if not ok:
                site = self._flag(node, kind, "PY_UNCHECKED",
                                  "Popen: returncode / wait() result never compared (or never waited)")
        if site is None:
            site = Site(self.path, node.lineno, kind)
        self.sites.append(site)

    def _escapes(self, scope, name):
        """The result object leaves this function (returned, passed on, stored): whoever
        receives it is responsible for the status."""
        for n in ast.walk(scope):
            if not (isinstance(n, ast.Name) and n.id == name and isinstance(n.ctx, ast.Load)):
                continue
            p = self.parents.get(n)
            while isinstance(p, (ast.Tuple, ast.List, ast.Dict, ast.Set, ast.Starred)):
                p = self.parents.get(p)
            if isinstance(p, (ast.Return, ast.Yield, ast.YieldFrom)):
                return True
            if isinstance(p, ast.Call) and (n in p.args or any(k.value is n for k in p.keywords)) \
                    and getattr(p.func, "id", getattr(p.func, "attr", "")) not in (
                        "print", "len", "str", "repr", "type", "isinstance"):
                return True
            if isinstance(p, ast.Assign) and any(isinstance(t, (ast.Attribute, ast.Subscript))
                                                 for t in p.targets):
                return True
        return False

    def _var_decided_call(self, scope, name, meth):
        for n in ast.walk(scope):
            if isinstance(n, ast.Call) and isinstance(n.func, ast.Attribute) and \
                    n.func.attr == meth and isinstance(n.func.value, ast.Name) and \
                    n.func.value.id == name:
                return True
        return False

    def _wait_decided(self, scope, name):
        for n in ast.walk(scope):
            if isinstance(n, ast.Call) and isinstance(n.func, ast.Attribute) and \
                    n.func.attr in ("wait", "poll") and isinstance(n.func.value, ast.Name) and \
                    n.func.value.id == name:
                p = self.parents.get(n)
                if not isinstance(p, ast.Expr):
                    return True
        return False


def is_os_name(mod, name):
    return mod == "os" and name in OS_FUNCS


def lint_python(text, path="<text>"):
    try:
        tree = ast.parse(text)
    except SyntaxError as e:
        return [Site(path, e.lineno or 1, "qemu", [Finding(path, e.lineno or 1, "PY_UNCHECKED",
                                                         "cannot parse: %s" % e.msg)])]
    v = _PyVisitor(path, text.split("\n"))
    return v.run(tree)


# --------------------------------------------------------------------------- driver


def classify(path):
    """('sh'|'make'|'py'|'', is_fixture) from the file name or shebang."""
    base = os.path.basename(path)
    fixture = base.endswith(".fixture")
    if fixture:
        base = base[:-len(".fixture")]
    if base.endswith((".sh", ".bash")):
        return "sh", fixture
    if base.endswith(".py"):
        return "py", fixture
    if base.endswith((".mk", ".mak")) or base in ("Makefile", "GNUmakefile", "makefile"):
        return "make", fixture
    try:
        with open(path, "rb") as f:
            head = f.read(80)
    except OSError:
        return "", fixture
    if head.startswith(b"#!"):
        line = head.split(b"\n", 1)[0]
        if re.search(rb"\b(ba|da|k|z|)sh\b", line):
            return "sh", fixture
        if b"python" in line:
            return "py", fixture
    return "", fixture


def lint_text(text, kind, path="<text>"):
    """Lint source text of kind 'sh', 'make' or 'py'. Returns a list of Sites."""
    if kind == "py":
        return lint_python(text, path)
    sites = lint_shell(text, path, make=(kind == "make"))
    return sites


def lint_file(path):
    kind, _ = classify(path)
    if not kind:
        return []
    try:
        with open(path, "r", errors="replace") as f:
            text = f.read()
    except OSError:
        return []
    return lint_text(text, kind, path)


def walk(paths, with_fixtures=False):
    for p in paths:
        if os.path.isfile(p):
            yield p
            continue
        for root, dirs, files in os.walk(p):
            dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS)
            for fn in sorted(files):
                full = os.path.join(root, fn)
                if (fn.endswith(".fixture") or "lint_fixtures" in full.split(os.sep)) \
                        and not with_fixtures:
                    continue
                if os.path.islink(full):
                    continue
                if classify(full)[0]:
                    yield full


def default_paths():
    cands = ["tests", "scripts", "tools", "make", "Makefile"]
    return [c for c in cands if os.path.exists(c)]


def main(argv=None):
    ap = argparse.ArgumentParser(prog="lint_runners.py", description=__doc__.split("\n\n")[0])
    ap.add_argument("paths", nargs="*")
    ap.add_argument("--list", action="store_true", help="print every launch site, not only findings")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--fixtures", action="store_true", help="also walk *.fixture files")
    a = ap.parse_args(argv)
    paths = a.paths or default_paths()
    if not paths:
        print("lint_runners: nothing to scan (no PATH and no tests/ scripts/ tools/ here)",
              file=sys.stderr)
        return 2
    for p in paths:
        if not os.path.exists(p):
            print("lint_runners: no such path: %s" % p, file=sys.stderr)
            return 2
    sites, nfiles = [], 0
    for f in walk(paths, a.fixtures):
        nfiles += 1
        sites.extend(lint_file(f))
    findings = [f for s in sites for f in s.findings if not f.suppressed]
    suppressed = [f for s in sites for f in s.findings if f.suppressed]
    if a.json:
        print(json.dumps({"files": nfiles, "launch_sites": len(sites),
                          "findings": [f.__dict__ for f in findings],
                          "suppressed": [f.__dict__ for f in suppressed],
                          "sites": [{"path": s.path, "line": s.line, "kind": s.kind,
                                     "verdict": ("finding" if any(not f.suppressed for f in s.findings)
                                                 else "suppressed" if s.findings else "ok")}
                                    for s in sites]}, indent=2))
    else:
        if a.list:
            for s in sorted(sites, key=lambda s: (s.path, s.line)):
                live = [f for f in s.findings if not f.suppressed]
                v = ("FINDING " + ",".join(sorted({f.rule for f in live}))) if live else \
                    ("suppressed" if s.findings else "ok")
                print("%s:%d: launch(%s) -> %s" % (s.path, s.line, s.kind, v))
        for f in sorted(findings, key=lambda f: (f.path, f.line, f.rule)):
            print(f.text())
        if a.list:
            for f in sorted(suppressed, key=lambda f: (f.path, f.line)):
                print(f.text())
        print("lint_runners: %d files, %d launch sites, %d findings, %d suppressed"
              % (nfiles, len(sites), len(findings), len(suppressed)), file=sys.stderr)
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
