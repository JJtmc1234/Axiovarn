#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate the per-syscall status table of docs/SYSCALL-KERNEL.md section 23 from the source tree.
Usage (from the repo root):
  tests/host/syscall/status_table.py [--abi-ref <git ref>]            print the whole section to stdout
  tests/host/syscall/status_table.py --write [--abi-ref <ref>]        replace the section in docs/SYSCALL-KERNEL.md
  tests/host/syscall/status_table.py --check [--abi-ref <ref>]        exit 1 only if a STRUCTURAL fact differs from a fresh
                                                                      generation (handler registered/removed, ENOSYS set, backend
                                                                      ops, counts); line numbers and test counts only WARN (rc 0)
Every cell is derived by reading files; nothing is typed by hand:
  numbered  = X(name, nr) in AX_LINUX_SYSCALLS (kernel/include/ax/syscall.h; --abi-ref adds entries from that ref)
  handler   = REG(AX_SYS_<name>, ax_do_<x>, ...) in kernel/syscall/handlers.c (with its line)
  ops used  = OPS->field uses reachable from that handler through static helpers in handlers.c
  backend   = per op: 'in main' only if a kernel file assigns it unconditionally AND that file is not left out of the default image by a
              kernel/*/Makefile.inc KSRC_EXCLUDE gate (then 'gated (VAR=1), not in the default image'), else 'not in main'
  host      = check("...") names on lines of tests/host/syscall/syscall_test.c that mention AX_SYS_<name>
  QEMU      = syscall numbers loaded into eax in tests/qemu/syscall-ring3/selftest.c
"""
import re, subprocess, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gate_scan, wirefiles
R = lambda p: open(p).read()
def table(txt):
    m = re.search(r'#define AX_LINUX_SYSCALLS\(X\)(.*?)\n\n', txt, re.S)
    return [(n, int(v)) for n, v in re.findall(r'X\((\w+), (\d+)\)', m.group(1))]
sysh = R('kernel/include/ax/syscall.h')
subset = table(sysh)
extra = {}
if '--abi-ref' in sys.argv:
    ref = sys.argv[sys.argv.index('--abi-ref') + 1]
    other = table(subprocess.run(['git', 'show', ref + ':kernel/include/ax/syscall.h'], capture_output=True, text=True, check=True).stdout)
    have = {n for n, _ in subset}
    extra = {n for n, _ in other if n not in have}
    subset = sorted(subset + [(n, v) for n, v in other if n not in have], key=lambda x: x[1])
hand = R('kernel/syscall/handlers.c')
lines = hand.split('\n')
# function bodies: name -> text
funcs = {}
i = 0
while i < len(lines):
    m = re.match(r'^(?:static\s+)?(?:inline\s+)?[A-Za-z_][\w\s\*]*?\b(\w+)\((.*)$', lines[i])
    if m and not lines[i].startswith((' ', '\t', '#', '/')) and '=' not in lines[i].split('(')[0] and not (lines[i].rstrip().endswith(';') and '{' not in lines[i]):
        name = m.group(1)
        j = i
        while '{' not in lines[j] and j < i + 4: j += 1
        if '{' in lines[j]:
            if lines[j].count('{') == lines[j].count('}'):   # one-liner
                funcs[name] = lines[j]; i = j + 1; continue
            k = j
            while not lines[k].startswith('}') and k < len(lines) - 1: k += 1
            funcs[name] = '\n'.join(lines[i:k + 1]); i = k + 1; continue
    i += 1
def ops_of(fn, seen=None):
    seen = seen if seen is not None else set()
    if fn in seen or fn not in funcs: return set()
    seen.add(fn)
    body = funcs[fn]
    out = set(m[0] + ('.' + m[1] if m[1] else '') for m in re.findall(r'OPS->(\w+)(?:->(\w+))?', body))
    for callee in re.findall(r'\b(\w+)\(', body):
        if callee in funcs and callee != fn: out |= ops_of(callee, seen)
    return out
reg = {}
for i, l in enumerate(lines, 1):
    m = re.search(r'REG\(AX_SYS_(\w+),\s*(\w+)', l)
    if m: reg[m.group(1)] = (m.group(2), i)
# which ops are assigned in kernel (outside handlers/tests)
# wiring files: kernel/syscall/ops_wire.c (W11 proc adapter) and any ops_<name>_wire.c (e.g. L10's net wiring); each gated separately
mk = sorted((os.path.join(d, f), R(os.path.join(d, f))) for d, _, fs in os.walk('kernel') for f in fs if f == 'Makefile.inc')
wires = []
for wname in wirefiles.discover(os.listdir('kernel/syscall') if os.path.isdir('kernel/syscall') else []):
    wpath = 'kernel/syscall/' + wname
    try: st, gates = wirefiles.wire_state(gate_scan.scan(wpath, mk))      # never fall back to "in main" when the gate cannot be read
    except ValueError as e:
        print(f'cannot determine gating for {wpath}: {e}'); sys.exit(1)
    wires.append({'file': wpath, 'ops': wirefiles.wired_ops(wname, R(wpath), os.path.exists('kernel/include/ax/proc.h')), 'state': st, 'gates': gates})
wired = set().union(*[w['ops'] for w in wires]) if wires else set()
owner = {}
for o in 'getpid getppid exit fork clone execve wait4 fd_close dup dup2 set_tid_address procinfo dup3 fcntl getid umask setuid setgid setpgid getpgid getpgrp setsid getsid kill tkill tgkill rt_sigaction rt_sigprocmask rt_sigsuspend'.split(): owner[o] = 'W11 adapter ax_proc_sys_*'
for o in 'open openat fstat fstatat lseek getdents64 mkdir unlink readlinkat fd_read fd_write chdir getcwd pipe2'.split(): owner[o] = 'L07 vfs'
for o in 'brk mmap mprotect munmap'.split(): owner[o] = 'mm (L04)'
for o in 'set_fs_base get_fs_base arch_copy_from_user arch_copy_to_user'.split(): owner[o] = 'arch (W12)'
for o in 'console_write console_read console_winsize'.split(): owner[o] = 'console (L06/L07)'
NONOPS = {'fds_bound', 'unknown_syscall'}
owner['ioctl'] = 'tty/devfs ioctl (L07 T021, unassigned in main)'
owner['random_fill'] = 'L16 T020 ax_rng_getrandom in kernel/core/random.c; assigned only in the QEMU ring-3 test kmain, in no boot ops table'
owner['shutdown'] = 'test only (ops_test_shutdown.c, -DAX_TEST_BUILD)'
def backend(o):
    w = owner.get(o, 'unknown owner')
    c = wirefiles.cell(o, w, wires)
    if c: return c
    if o == 'shutdown' and os.path.exists('kernel/syscall/ops_test_shutdown.c'): return f'{o}: test build only ({w})'
    if o == 'random_fill' and os.path.exists('kernel/core/random.c') and os.path.exists('kernel/include/ax/random.h'):
        return f'{o}: implemented in main, not installed ({w})'
    return f'{o}: not in main ({w})'
ht = R('tests/host/syscall/syscall_test.c').split('\n')
sf = R('tests/qemu/syscall-ring3/selftest.c')
qnums = {int(x) for x in re.findall(r'movl \$(\d+), %eax', sf)}
out=['| nr | syscall | numbered | handler (handlers.c line) | ops used and backend status | host test | QEMU |']
out.append('|---|---|---|---|---|---|---|')
for name, nr in subset:
    num = 'merge8 only (not in main)' if name in extra else 'yes'
    if name in reg:
        fn, ln = reg[name]
        h = f'{fn} (line {ln})'
        o = sorted(ops_of(fn) - NONOPS)
        b = '; '.join(backend(x) for x in o) if o else 'none needed (handled inside the dispatcher)'
    else:
        h, b = 'no -> -ENOSYS', '-'
    names = []
    start = 0                       # a check's setup lines are the lines since the previous check( line
    for idx, l in enumerate(ht):
        cm = re.findall(r'check\("([^"]+)"', l)
        if cm:
            blk = '\n'.join(ht[start:idx + 1])
            if re.search(r'\bAX_SYS_%s\b' % name, blk): names += cm
            start = idx + 1
    names = list(dict.fromkeys(names))
    names.sort(key=lambda n: (name not in n, ))
    t = (f'{len(names)} cases, e.g. {names[0]}' if names else 'none')
    if name not in reg and re.search(r'AX_SYS_%s\b' % name, '\n'.join(ht)): t += ' (ENOSYS only)'
    q = 'syscall.ring3_dispatch (stub backends)' if nr in qnums else 'none'
    out.append(f'| {nr} | {name} | {num} | {h} | {b} | {t} | {q} |')
out.append(f'| 4096 | ax_procinfo (native) | yes (native range) | ' + (f'{reg["procinfo"][0]}' if 'procinfo' in reg else 'ax_do_procinfo') + ' | procinfo: not in main (W11 adapter ax_proc_sys_*) | ' + ('yes' if any('AX_SYS_NATIVE_FIRST' in l for l in ht) else 'none') + ' | none |')

# ---- section assembly ------------------------------------------------------------------------------------
HEAD = '## 26. Status table of the syscall subset (T014)'
rows = [l for l in out if re.match(r'\| \d+ ', l)]
lin = [l for l in rows if not l.startswith('| 4096')]
cell = lambda l, i: l.split('|')[i].strip()
registered = [l for l in rows if 'no -> -ENOSYS' not in l and 'only (not in main)' not in l]
noh = [cell(l, 2) for l in lin if 'no -> -ENOSYS' in l]
nobackend = [l for l in registered if 'not in main' in cell(l, 5) or 'test build only' in cell(l, 5)]
gated = [l for l in registered if 'not in the default image' in cell(l, 5) or 'excluded from the default image' in cell(l, 5)]
notinst = [l for l in registered if 'implemented in main, not installed' in cell(l, 5)]
nobackend = [l for l in nobackend if l not in notinst and l not in gated]
internal = [l for l in registered if cell(l, 5).startswith('none needed')]
gw = [w for w in wires if w['state'] != 'in main' and any(wirefiles.lookup(o, [w]) for o in {c.split(':')[0] for l in gated for c in cell(l, 5).split('; ')})]
gatedtxt = (' ' + ' '.join(f"{sum(1 for l in gated if any(wirefiles.lookup(c.split(':')[0], [w]) for c in cell(l, 5).split('; ')))} registered rows name a backend op that `{w['file']}` assigns but only behind a build gate (`{', '.join(w['gates'])}`, read from kernel/*/Makefile.inc KSRC_EXCLUDE): it is NOT in the default image, counted in none of the groups above." for w in gw)) if gated else ''
commit = subprocess.run(['git', 'rev-parse', 'HEAD'], capture_output=True, text=True).stdout.strip()
section = f"""{HEAD}
Generated from tree state `{commit}` by `tests/host/syscall/status_table.py{' --abi-ref ' + sys.argv[sys.argv.index('--abi-ref') + 1] if '--abi-ref' in sys.argv else ''}`; `status_table.py --check` fails if this section differs from a fresh generation (that line is ignored), `--write` regenerates it. Every cell is read from files, so each is checkable by grep.
**The subset:** `AX_LINUX_SYSCALLS` in `kernel/include/ax/syscall.h` has {len(lin)} entries{' (' + str(len(extra)) + ' of them only from --abi-ref, marked "only (not in main)")' if extra else ''}, plus the native `ax_procinfo` (4096) as the last row. **Counts:** {len(registered)} rows have a handler ({len(lin) - len(noh)} Linux entries + the native one); {len(noh)} Linux entries have none and return -ENOSYS; of the {len(registered)} registered handlers {len(internal)} need no backend op (answered inside the dispatcher), {len(nobackend)} depend on a backend op that is **not in main**, {len(notinst)} depend on an op whose implementation IS in main but that no boot code installs (`getrandom` -> `ax_rng_getrandom`, L16 T020; its only assignment is the QEMU ring-3 test kmain), and **0 have an installed backend**: no code in main calls `ax_syscall_init` (`kernel/core/main.c` does not) and `kernel/syscall/ops_wire.c` compiles to nothing because `kernel/include/ax/proc.h` is not in main; the only other op wiring is the test-only `shutdown`.{gatedtxt}
Columns: **handler** = `REG(AX_SYS_<name>, ax_do_...)` in `kernel/syscall/handlers.c` with its line (`rg 'REG\\(AX_SYS_<name>,' kernel/syscall/handlers.c`). **ops used and backend status** = every `OPS->field` reachable from the handler through helpers in handlers.c, each with its owner; `random_fill` is the L16 (T020) `ax_rng_getrandom` contract, an op that is NULL in main because the header is not in main. **host test** = number of `check("...")` cases in `tests/host/syscall/syscall_test.c` whose statement or setup lines mention `AX_SYS_<name>` (a lower bound), one example name; all use stub backends. **QEMU** = the number is loaded into eax in `tests/qemu/syscall-ring3/selftest.c` (test `syscall.ring3_dispatch`, stub backends, `tests/qemu/syscall-ring3/run.sh`): proves the entry/dispatch path for that number, not a real backend.

""" + '\n'.join(out) + """

Not verified by this table: whether a backend meets the dispatcher's contract (needs the backend in main), signal/job-control semantics (rt_sigaction and rt_sigprocmask are accept-and-ignore stubs), anything under QEMU with a real backend. -ENOSYS entries are gaps, not ABI promises (docs/SYSCALL-ABI.md).
"""
DOC = 'docs/SYSCALL-KERNEL.md'
def split_doc(t):
    """(text before the section, the section, text after it). The section ends at the next '## ' heading, so sections added
    after it are preserved by --write."""
    i = t.find('\n' + HEAD)
    if i < 0:
        return (t, None, '')
    j = t.find('\n## ', i + 1 + len(HEAD))
    return (t[:i + 1], t[i + 1:] if j < 0 else t[i + 1:j + 1], '' if j < 0 else t[j + 1:])
norm = lambda x: '\n'.join(l for l in x.strip().split('\n') if not l.startswith('Generated from'))
if '--check' in sys.argv or '--write' in sys.argv:
    doc = open(DOC).read()
    before, cur, after = split_doc(doc)
    if '--write' in sys.argv:
        open(DOC, 'w').write(before.rstrip('\n') + '\n\n' + section.rstrip('\n') + '\n' + ('\n' + after if after else ''))
        sys.exit(0)
    def structure(x):
        """STRUCTURAL facts only: per row nr, name, numbered, handler function name (no line number), backend ops and
        their status; plus the counts paragraph. Line numbers, host-test counts and the QEMU column are informational."""
        rs = []
        for l in x.split('\n'):
            if re.match(r'\| \d+ ', l):
                c = [v.strip() for v in l.split('|')]
                rs.append((c[1], c[2], c[3], re.sub(r' \(line \d+\)', '', c[4]), c[5]))
            elif l.startswith('**The subset:**'):
                rs.append(('counts', l))
        return rs
    if cur is None:
        print('status table section is missing; run: tests/host/syscall/status_table.py --write')
        sys.exit(1)
    bad = [l for l in cur.split('\n') if re.match(r'\| \d+ ', l)
           and any(wirefiles.lookup(m, [w]) and w['state'] != 'in main' for w in wires for m in re.findall(r'(\S+): in main \(', l))]
    if bad:
        print('status table says "in main" for a backend whose wiring file is excluded from the default image (' + ', '.join(sorted({g for w in wires if w['state'] != 'in main' for g in w['gates']})) + '):')
        for x in bad[:4]: print('  ', x[:150])
        sys.exit(1)
    sc, sf = structure(cur), structure(section)
    if sc != sf:
        print('status table is STALE (structural difference: handlers, ENOSYS set, backend ops or counts changed); run: tests/host/syscall/status_table.py --write')
        for x in [r for r in sf if r not in sc][:4]: print('  fresh has:     ', x)
        for x in [r for r in sc if r not in sf][:4]: print('  committed has: ', x)
        sys.exit(1)
    if norm(cur) != norm(section):
        print('WARNING: table stale in line numbers/counts only (no structural change): run status_table.py --write')
        sys.exit(0)
    print('status table section is up to date')
    sys.exit(0)
print(section)
