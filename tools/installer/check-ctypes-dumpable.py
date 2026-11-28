#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Static check: a Python file that really loads a C library through ctypes must make its own
process non-dumpable first (core-dump rule, L09/Archie 2026-11-28).

usage: check-ctypes-dumpable.py ROOT      (scans tools/installer and tests/installer; exit 1 on findings)

What counts as a real load: CDLL(x) / ctypes.CDLL(x) where x is not the constant None, or any
cdll.<name> / ctypes.cdll.<name> use. CDLL(None) is libc itself and is not a load.
Proof (comments and docstrings are ignored because this reads the AST):
  * product code (tools/installer): a PR_SET_DUMPABLE call (prctl first argument 4 or a name ending in
    PR_SET_DUMPABLE) AND a PR_GET_DUMPABLE read-back (first argument 3 or a name ending in PR_GET_DUMPABLE),
    both on a line before the first real load. A function in the same file that contains both counts when
    it is called before the first load.
  * tests: the set call (same rules) or `from/import _paths` plus a name containing "dump".
Limits: line order is not control flow. This shows the calls are present and placed before the load, not
that they run on every path. The coredumpctl check stays a separate step.
"""
import ast
import os
import sys

SET_N, GET_N = 4, 3


def _name(n):
    if isinstance(n, ast.Name):
        return n.id
    if isinstance(n, ast.Attribute):
        b = _name(n.value)
        return (b + "." if b else "") + n.attr
    return ""


def _kind(call):
    """'set', 'get' or None for a prctl(...) call."""
    if not call.args or not _name(call.func).endswith("prctl"):
        return None
    a = call.args[0]
    if isinstance(a, ast.Constant) and a.value == SET_N:
        return "set"
    if isinstance(a, ast.Constant) and a.value == GET_N:
        return "get"
    nm = _name(a)
    if nm.endswith("PR_SET_DUMPABLE"):
        return "set"
    if nm.endswith("PR_GET_DUMPABLE"):
        return "get"
    return None


def _is_load(call):
    nm = _name(call.func)
    if nm.endswith("CDLL"):
        if call.args and isinstance(call.args[0], ast.Constant) and call.args[0].value is None:
            return False
        return True
    return False


def check(path, product):
    src = open(path, encoding="utf-8", errors="replace").read()
    try:
        tree = ast.parse(src)
    except SyntaxError as e:
        return [f"{path}: syntax error line {e.lineno}"]
    loads = [n.lineno for n in ast.walk(tree) if isinstance(n, ast.Call) and _is_load(n)]
    loads += [n.lineno for n in ast.walk(tree) if isinstance(n, ast.Attribute) and _name(n).startswith(("cdll.", "ctypes.cdll."))]
    if not loads:
        return []
    first = min(loads)
    funcs = {}   # name -> set of kinds inside it
    for f in ast.walk(tree):
        if isinstance(f, (ast.FunctionDef, ast.AsyncFunctionDef)):
            ks = {_kind(c) for c in ast.walk(f) if isinstance(c, ast.Call)} - {None}
            if ks:
                funcs[f.name] = ks
    inside = {id(c) for f in ast.walk(tree) if isinstance(f, (ast.FunctionDef, ast.AsyncFunctionDef)) and f.name in funcs
              for c in ast.walk(f)}
    events = []   # (line, kind)
    for c in ast.walk(tree):
        if not isinstance(c, ast.Call):
            continue
        k = _kind(c)
        if k:
            events.append((c.lineno, k))
        fn = _name(c.func).split(".")[-1]
        if fn in funcs and id(c) not in inside:
            events += [(c.lineno, kk) for kk in funcs[fn]]
        elif fn in funcs:
            events += [(c.lineno, kk) for kk in funcs[fn]]   # called from another function body
    kinds_before = {k for ln, k in events if ln < first}
    if product:
        if {"set", "get"} <= kinds_before:
            return []
        return [f"{path}:{first}: product code loads a C library via ctypes without PR_SET_DUMPABLE and a PR_GET_DUMPABLE "
                f"read-back before the first load (have before line {first}: {sorted(kinds_before) or 'none'})"]
    if "set" in kinds_before:
        return []
    helper = any(isinstance(n, (ast.Import, ast.ImportFrom)) and "_paths" in (getattr(n, "module", "") or "") +
                 " ".join(a.name for a in n.names) for n in ast.walk(tree)) and "dump" in src.lower()
    if helper:
        return []
    return [f"{path}:{first}: test loads a C library via ctypes without PR_SET_DUMPABLE or the _paths nodump helper"]


def main(argv):
    root = argv[1] if len(argv) > 1 else "."
    bad = []
    for sub in ("tools/installer", "tests/installer"):
        for dp, dn, fn in os.walk(os.path.join(root, sub)):
            dn[:] = [d for d in dn if d not in ("__pycache__", ".git")]
            for f in fn:
                if f.endswith(".py") and f != os.path.basename(__file__):
                    p = os.path.join(dp, f)
                    rel = os.path.relpath(p, root)
                    bad += [b.replace(p, rel, 1) for b in check(p, rel.startswith("tools/installer"))]
    for b in sorted(bad):
        print(b)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
