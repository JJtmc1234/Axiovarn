# SPDX-License-Identifier: MIT
"""Find out whether a source file is left out of the default kernel image by a Makefile.inc build gate.
A fragment excludes files with `KSRC_EXCLUDE += <paths>`; if that line sits inside `ifneq ($(VAR),1)` / `ifeq ($(VAR),0)`-style
conditionals the file is GATED behind VAR (the image only has it with VAR=1); outside any conditional it is excluded unconditionally.
exclusion_gate(path, makefile_texts) -> None (not excluded: part of the default image) | ('VAR=1', ...) gating variables
                                         | ('unconditional',)
Used by status_table.py (wording of the backend cell and the --check guard) and tested by test_gate_scan.py."""
import os, re

_COND = re.compile(r'^\s*(ifneq|ifeq)\s*\(\s*\$\((\w+)\)\s*,\s*([^)]*)\)')

def exclusion_gate(path, texts):
    base = os.path.basename(path)
    found = None
    for txt in texts:
        stack = []                       # (kind, var, val) per open conditional
        for line in txt.split('\n'):
            m = _COND.match(line)
            if m: stack.append((m.group(1), m.group(2), m.group(3).strip())); continue
            if re.match(r'^\s*(ifdef|ifndef)\b', line): stack.append(('other', '', '')); continue
            if re.match(r'^\s*else\b', line) and stack:
                k, v, val = stack[-1]
                stack[-1] = ({'ifneq': 'ifeq', 'ifeq': 'ifneq'}.get(k, 'other'), v, val); continue
            if re.match(r'^\s*endif\b', line) and stack: stack.pop(); continue
            m = re.match(r'^\s*KSRC_EXCLUDE\s*\+?=\s*(.*)$', line)
            if m and (path in m.group(1).split() or re.search(r'(^|[ /])' + re.escape(base) + r'(\s|$)', m.group(1))):
                gates = []
                for k, v, val in stack:
                    if v and ((k == 'ifneq' and val == '1') or (k == 'ifeq' and val == '0')): gates.append(f'{v}=1')
                    elif v and ((k == 'ifeq' and val == '1') or (k == 'ifneq' and val == '0')): gates.append(f'{v}=0')
                    else: gates.append('conditional')
                found = tuple(gates) if gates else ('unconditional',)
    return found
