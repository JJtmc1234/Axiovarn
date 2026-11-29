# SPDX-License-Identifier: MIT
"""Is a source file part of the DEFAULT kernel image, or left out by a Makefile.inc `KSRC_EXCLUDE` gate?
scan(path, [(fragment_path, text), ...]) -> dict(kind, gates, hits, unknown):
  kind 'none'          no fragment excludes the file                             -> the table may say "in main"
  kind 'gated'         excluded in the default build, included with VAR=1 etc.   -> "gated (VAR=1), not in the default image"
  kind 'unconditional' excluded by a line outside any conditional                -> "excluded from the default image"
  kind 'unknown'       the file (or a construct that could expand to it) is mentioned in a way this reader cannot parse
                       -> the caller must FAIL ("cannot determine gating"), never fall back to 'none'
Several fragments: all hits are reported; the strongest claim wins (unknown > unconditional > gated > none).
Understood: =, :=, +=, ?= assignments; backslash continuation lines; variables ($(X) / ${X}, also KERNEL_DIR -> kernel) that expand into
KSRC_EXCLUDE; $(wildcard pattern) matched with fnmatch; ifeq/ifneq in the (a,b), "a" "b" and 'a' 'b' forms with the variable on either side;
ifdef/ifndef; else/endif. Paths are matched as FULL repo-relative paths (a same-named file in another directory never matches).
Conditions are evaluated for the DEFAULT build (the variables unset); a variable that any fragment assigns itself makes its condition
unknown. AX_GATE_MUTATE=<rule> switches one rule off so tests/host/syscall/test_gate_scan.py can prove each rule is needed."""
import os, re, fnmatch, posixpath

MUT = os.environ.get('AX_GATE_MUTATE', '')

def _logical_lines(text):
    out, cur = [], ''
    for raw in text.split('\n'):
        line = raw
        if MUT != 'nocont' and line.rstrip().endswith('\\'):
            cur += line.rstrip()[:-1] + ' '
            continue
        out.append(cur + line); cur = ''
    if cur: out.append(cur)
    return [re.sub(r'(?<!\\)#.*$', '', l).rstrip() for l in out]

def _operands(rest):
    """ifeq/ifneq operands: '(a,b)' or '"a" "b"' / "'a' 'b'"; None if unparsable."""
    rest = rest.strip()
    if rest.startswith('('):
        depth = 0; split = None
        for i, ch in enumerate(rest):
            if ch == '(': depth += 1
            elif ch == ')':
                depth -= 1
                if depth == 0: end = i; break
            elif ch == ',' and depth == 1 and split is None: split = i
        else: return None
        if split is None: return None
        return rest[1:split].strip(), rest[split + 1:end].strip()
    if MUT != 'noquote':
        m = re.match(r'''^(["'])(.*?)\1\s+(["'])(.*?)\3\s*$''', rest)
        if m: return m.group(2), m.group(4)
    return None

def _var(x):
    m = re.fullmatch(r'\$[({](\w+)[)}]', x.strip())
    return m.group(1) if m else None

def _cond(kind, rest, assigned):
    """-> ('active', label) | ('inactive', None) | ('unknown', why) for the DEFAULT build."""
    if kind in ('ifdef', 'ifndef'):
        v = rest.strip()
        if not re.fullmatch(r'\w+', v) or v in assigned: return ('unknown', f'{kind} {v}')
        return ('active', f'{v} set') if kind == 'ifndef' else ('inactive', None)
    ops = _operands(rest)
    if ops is None: return ('unknown', f'{kind} {rest.strip()}')
    a, b = ops
    va, vb = _var(a), _var(b)
    if MUT != 'noquote' and va is None and vb is not None: a, b, va, vb = b, a, vb, va   # reversed operands: (1,$(V))
    if va is None or '$' in b or vb is not None: return ('unknown', f'{kind} ({a},{b})')
    if va in assigned: return ('unknown', f'{kind} on {va}, which a fragment assigns')
    true = (b == '') if kind == 'ifeq' else (b != '')        # the variable is unset -> expands to the empty string
    if not true: return ('inactive', None)
    return ('active', f'{va}={b}' if kind == 'ifneq' and b else f'{va} set')

def _expand(val, var, depth=0):
    val = val.replace('$(KERNEL_DIR)', 'kernel').replace('${KERNEL_DIR}', 'kernel')
    if MUT == 'novars' or depth > 6: return val
    return re.sub(r'\$[({](\w+)[)}]', lambda m: _expand(var[m.group(1)], var, depth + 1) if m.group(1) in var else m.group(0), val)

def scan(path, fragments):
    base, dirn = posixpath.basename(path), posixpath.dirname(path)
    assigned = set(); var = {}
    for _, txt in fragments:                    # pass 1: variables
        for l in _logical_lines(txt):
            m = re.match(r'^\s*(\w+)\s*(\?=|:=|\+=|=)\s*(.*)$', l)
            if m and m.group(1) != 'KSRC_EXCLUDE':
                n, op, v = m.groups(); assigned.add(n)
                var[n] = (var.get(n, '') + ' ' + v) if op == '+=' and n in var else v
    hits, unknown = [], []
    for fname, txt in fragments:                # pass 2: conditionals + exclusions
        stack = []                              # (kind, rest, state, label)
        for l in _logical_lines(txt):
            m = re.match(r'^\s*(ifeq|ifneq|ifdef|ifndef)\b(.*)$', l)
            if m:
                st, lab = _cond(m.group(1), m.group(2), assigned)
                stack.append([m.group(1), m.group(2), st, lab]); continue
            if re.match(r'^\s*else\b', l) and stack:
                k, r, st, lab = stack[-1]
                flip = {'ifeq': 'ifneq', 'ifneq': 'ifeq', 'ifdef': 'ifndef', 'ifndef': 'ifdef'}[k]
                st2, lab2 = _cond(flip, r, assigned); stack[-1] = [flip, r, st2, lab2]; continue
            if re.match(r'^\s*endif\b', l):
                if stack: stack.pop()
                continue
            m = re.match(r'^\s*KSRC_EXCLUDE\s*(\+=|=)\s*(.*)$' if MUT == 'noassign' else r'^\s*KSRC_EXCLUDE\s*(\?=|:=|\+=|=)\s*(.*)$', l)
            if not m: continue
            value = _expand(m.group(2), var)
            found = False
            for g in re.findall(r'\$\(wildcard\s+([^)]*)\)', value):
                for pat in g.split():
                    if fnmatch.fnmatchcase(path, posixpath.normpath(pat)): found = True
            rest = re.sub(r'\$\(wildcard\s+[^)]*\)', ' ', value)
            for tok in rest.split():
                t = posixpath.normpath(tok) if '$' not in tok else tok
                if MUT == 'basename':
                    if posixpath.basename(t) == base: found = True
                elif t == path: found = True
                elif '$' not in tok and '/' not in tok and tok == base: unknown.append((fname, l.strip(), 'bare file name: directory unknown'))
            mention = (path in value) or (re.search(r'(^|[\s(,])' + re.escape(base) + r'($|[\s),])', value) is not None and not found) or ('$(shell' in value and dirn in value)
            if mention and not found and MUT != 'nounknown':
                unknown.append((fname, l.strip(), 'mentions the file inside a construct this reader cannot evaluate'))
                continue
            if not found: continue
            states = [s for _, _, s, _ in stack]
            if 'unknown' in states:
                unknown.append((fname, l.strip(), 'inside a condition this reader cannot evaluate')); continue
            if 'inactive' in states: continue            # not excluded in the default build
            labels = [lab for _, _, s, lab in stack if s == 'active']
            hits.append((fname, l.strip(), tuple(labels)))
    if unknown and MUT != 'nounknown': kind = 'unknown'
    elif any(not h[2] for h in hits): kind = 'unconditional'
    elif hits: kind = 'gated'
    else: kind = 'none'
    if MUT == 'lastwins' and hits: kind = 'unconditional' if not hits[-1][2] else 'gated'
    gates = tuple(sorted({g for h in hits for g in h[2]}))
    return {'kind': kind, 'gates': gates, 'hits': hits, 'unknown': unknown}
