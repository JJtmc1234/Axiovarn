# SPDX-License-Identifier: MIT
"""Backend wiring files for the status table (docs/SYSCALL-KERNEL.md section 26).
A wiring file is kernel/syscall/ops_wire.c (W11's process adapter, `ax_proc_sys_*`, active only when kernel/include/ax/proc.h exists) or
any kernel/syscall/ops_<name>_wire.c (generic: every `.slot = [&]ax_symbol` designated initializer; e.g. L10's `ops_net_wire.c` with `.sock = &...`).
Each file is gated separately: gate_scan.scan() reads kernel/*/Makefile.inc KSRC_EXCLUDE for THAT file.
AX_WIRE_MUTATE=<rule> switches one rule off for tests/host/syscall/test_wirefiles.py (firstonly, nopfx, nogate)."""
import os, re
MUT = os.environ.get('AX_WIRE_MUTATE', '')

def discover(names):
    """File names (in kernel/syscall/) that are wiring files, sorted."""
    return sorted(n for n in names if re.fullmatch(r'ops_(\w+_)?wire\.c', n))

def wired_ops(name, text, has_proc_h=True):
    """Ops slots a wiring file assigns."""
    text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
    text = re.sub(r'//[^\n]*', '', text)
    if name == 'ops_wire.c':
        return set(re.findall(r'\.(\w+)\s*=\s*ax_proc_sys', text)) if has_proc_h else set()
    return set(re.findall(r'\.(\w+)\s*=\s*&?\s*ax_\w+', text))

def wire_state(scan):
    """gate_scan.scan() result -> (state, gates): 'in main' | 'gated' | 'excluded', or raises ValueError('cannot determine ...')."""
    if scan['kind'] == 'unknown': raise ValueError('cannot determine gating: ' + '; '.join(f'{f}: {l} ({w})' for f, l, w in scan['unknown'][:3]))
    if MUT == 'nogate' or scan['kind'] == 'none': return ('in main', ())
    if scan['kind'] == 'unconditional': return ('excluded', ('unconditional',))
    return ('gated', scan['gates'])

def lookup(op, wires):
    """wires: list of dicts {file, ops:set, state, gates}. The strongest claim wins when several files assign the op
    (excluded/gated beats in main: a doc must never say 'in main' if ANY wiring of it is gated away). Dotted ops (`sock.socketpair`,
    from OPS->sock->socketpair) match a wiring of their base slot. Returns the dict or None."""
    base = op.split('.')[0]
    hits = [w for w in (wires[:1] if MUT == 'firstonly' else wires) if op in w['ops'] or (MUT != 'nopfx' and base in w['ops'])]
    if not hits: return None
    order = {'excluded': 0, 'gated': 1, 'in main': 2}
    return sorted(hits, key=lambda w: order[w['state']])[0]

def cell(op, owner_label, wires):
    w = lookup(op, wires)
    if w is None: return None
    if w['state'] == 'in main': return f'{op}: in main ({owner_label})'
    if w['state'] == 'excluded': return f'{op}: excluded from the default image (KSRC_EXCLUDE) ({owner_label})'
    return f"{op}: gated ({', '.join(w['gates'])}), not in the default image ({owner_label})"
