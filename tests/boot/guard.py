#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""guard.py - safety gate for QEMU command lines (T004, owner L08-W10).

Purpose: make it impossible for the boot test harness to hand a physical
disk (above all JJ's other-OS NVMe) to QEMU. The runner MUST call this on the
final argv immediately before exec and refuse to start QEMU if it fails.

    guard.py [--rw-dir DIR]... [--] qemu-system-x86_64 ARGS...
    exit 0 = allowed, 1 = rejected (reasons on stderr), 2 = usage error

Python API:  check(argv, rw_dirs=(), cwd=None) -> list[str]   (empty = safe)
             assert_safe(argv, ...)  raises GuardError

Policy (deny by default, conservative on anything it cannot prove safe):
  1. (Only exception: the real /dev/null, char 1:3, as the entire value of
     -serial/-monitor/-debugcon/-parallel, e.g. -serial file:/dev/null.)
     No argument may name or resolve to a path under /dev or /proc, or to
     any block/char device node anywhere (symlinks and relative paths are
     resolved, dangling links into /dev included). Option values are split on
     , = : so file=, fat:, nbd:unix: and friends are all inspected.
  2. Every drive (-drive, -blockdev, -hdX, -fdX, -pflash, -mtdblock, -sd) must
     be read-only, or snapshotted (-snapshot / snapshot=on). CD-ROMs are
     read-only by nature. -blockdev must always be read-only=on.
     A snapshotted drive additionally needs its file= to resolve to a regular
     file (not a device, directory, fifo, missing path or protocol string).
     Exception: a writable pflash (OVMF VARS copy) is allowed only if the file
     lives inside one of rw_dirs (the per-run directory, $AXV_RUN_DIR).
  3. Host passthrough and escape hatches are rejected: host_device,
     host_cdrom, driver=nvme (userspace NVMe/VFIO), usb-host, vfio-*,
     scsi-generic, any semihosting spelling (guest access to host files),
     json: pseudo-protocol, fat:rw:, -readconfig, -set,
     -add-fd, -usbdevice, memory-backend-file, writable -virtfs/-fsdev.
  4. Headless only (JJ/Archie rule: agents never open GUI windows): argv must
     contain "-display none" or -nographic; any other -display value and
     -vnc/-spice/-sdl/-curses/-gtk are rejected.
  4b. Endpoints: -serial/-monitor/-qmp/-debugcon/-parallel must be none, /dev/null, file:/abs, unix:/abs or
     chardev:ID (no tcp/telnet/stdio/pty/udp/mon:); -chardev only a unix server socket; -netdev/-nic only none
     or user without hostfwd/guestfwd/smb/tftp; -gdb, -s, -incoming and -mon rejected. An open monitor lets
     blockdev-add reach a real disk at runtime; a forward opens a host port.
  5. Ambiguous option text (duplicate/contradictory readonly or snapshot
     keys, missing option values) is rejected.

Limits (be honest): the guard only sees the command line. It cannot stop a
guest-visible QMP/monitor `blockdev-add` at runtime, so harness code (QMP
diagnostics) must never issue drive/blockdev commands. It does a check at
call time, so call it right before exec. It only stats/realpaths; it never
opens any path.
"""
import os
import re
import stat
import sys

# Indirection so tests can fake device nodes without touching real ones.
_stat = os.stat
_realpath = os.path.realpath

DEV_RE = re.compile(r'(?<![A-Za-z0-9_.\-])/dev(?![A-Za-z0-9_.\-])')
SPLIT_RE = re.compile(r'[,=:]')

TRUE = {'on', 'true', 'yes', 'y'}
FALSE = {'off', 'false', 'no', 'n'}

# Whole-option rejections (name without leading dashes).
FORBIDDEN_OPTS = {
    'readconfig': 'config files can add arbitrary drives',
    'writeconfig': 'writes a host file',
    'set': 'can mutate drive options after checking',
    'add-fd': 'passes pre-opened descriptors we cannot inspect',
    'usbdevice': 'legacy option can attach host devices',
}
SIMPLE_DRIVES = {'hda', 'hdb', 'hdc', 'hdd', 'fda', 'fdb', 'mtdblock', 'sd',
                 'pflash'}
# Any item (bare name, key or value) equal to one of these is rejected.
FORBIDDEN_NAMES = {
    'host_device', 'host_cdrom', 'host_floppy', 'usb-host', 'vfio-pci',
    'vfio-pci-nohotplug', 'vfio-ap', 'vfio-ccw', 'scsi-generic',
    'pci-assign', 'igd-passthrough-i440fx', 'vhost-scsi', 'vhost-vdpa',
    'vhost-user-blk', 'vhost-user-blk-pci', 'vhost-scsi-pci',
    'memory-backend-file',
}
# Rejected only when it is the value of a *driver key (so -device nvme,
# the emulated controller, stays legal).
FORBIDDEN_DRIVER_VALUES = {'nvme', 'iscsi'}


class GuardError(Exception):
    pass


def _opt_name(tok):
    if len(tok) > 1 and tok[0] == '-' and not tok[1].isdigit():
        return tok.lstrip('-')
    return None


def parse_opts(s):
    """QEMU key=value,key=value (',,' is a literal comma).
    Returns list of (key, value); bare items come back as (item, None)."""
    items, cur, i = [], '', 0
    while i < len(s):
        c = s[i]
        if c == ',':
            if i + 1 < len(s) and s[i + 1] == ',':
                cur += ','
                i += 2
                continue
            items.append(cur)
            cur = ''
        else:
            cur += c
        i += 1
    items.append(cur)
    out = []
    for it in items:
        if not it:
            continue
        if '=' in it:
            k, v = it.split('=', 1)
            out.append((k.strip().lower(), v))
        else:
            out.append((it.strip().lower(), None))
    return out


def _flag(items, key):
    """Return (state, count): state True/False/None(unset or unparsable)."""
    vals = [v for k, v in items if k == key]
    if not vals:
        return None, 0
    v = (vals[-1] or '').lower()
    st = True if v in TRUE else False if v in FALSE else None
    # an unparsable value is treated as "not read-only" by callers
    return (st if st is not None else 'bad'), len(vals)


def _resolve(c, cwd):
    p = c if os.path.isabs(c) else os.path.join(cwd, c)
    return _realpath(p)


def _under(path, base):
    return path == base or path.startswith(base.rstrip('/') + '/')


SINK_OPTS = {'serial', 'monitor', 'debugcon', 'parallel'}


def _is_dev_null(r):
    """True only for the real null device (char 1:3)."""
    if r != '/dev/null':
        return False
    try:
        st = _stat(r)
    except (OSError, ValueError):
        return False
    return stat.S_ISCHR(st.st_mode) and (
        os.major(st.st_rdev), os.minor(st.st_rdev)) == (1, 3)


def _path_problem(c, cwd):
    """Return a reason string if candidate c is/leads to a device, else None."""
    if not c or len(c) > 4096:
        return None
    if '\0' in c:
        return 'NUL byte in path %r' % c
    if '/' not in c and c not in ('.', '..'):
        try:
            if not os.path.lexists(os.path.join(cwd, c)):
                return None
        except (OSError, ValueError):
            return None
    try:
        r = _resolve(c, cwd)
    except (OSError, ValueError):
        return 'cannot resolve path %r' % c
    if _under(r, '/dev'):
        how = '' if r == c else ' (resolves to %s)' % r
        return 'device path %s%s' % (c, how)
    if _under(r, '/proc'):
        return '/proc path %s (could expose a descriptor to a device)' % c
    try:
        mode = _stat(r).st_mode
    except (OSError, ValueError):
        return None
    if stat.S_ISBLK(mode) or stat.S_ISCHR(mode):
        return 'path %s is a block/char device node (resolves to %s)' % (c, r)
    return None


def _scan_token(tok, cwd, out, sink=False):
    low = tok.lower()
    if sink and tok in ('/dev/null', 'file:/dev/null') and _is_dev_null('/dev/null'):
        return  # discarding output to the null device is harmless
    if DEV_RE.search(tok):
        out.append('argument mentions /dev: %r' % tok)
    if 'json:' in low:
        out.append('json: pseudo-protocol not allowed: %r' % tok)
    if 'semihosting' in low:
        out.append('semihosting lets the guest read/write host files: %r' % tok)
    if 'fat:rw:' in low:
        out.append('writable host directory (fat:rw:): %r' % tok)
    if 'nvme://' in low:
        out.append('userspace NVMe (nvme://) not allowed: %r' % tok)
    cands = {tok}
    cands.update(p for p in SPLIT_RE.split(tok) if p)
    # also the value after fat:/file: style prefixes with spaces trimmed
    for c in sorted(cands):
        why = _path_problem(c, cwd)
        if why:
            out.append(why)
    for k, v in parse_opts(tok) if (',' in tok or '=' in tok) else [(low, None)]:
        for name in (k, (v or '').lower()):
            if name in FORBIDDEN_NAMES:
                out.append('forbidden passthrough/escape: %r in %r' % (name, tok))
        if k.endswith('driver') and (v or '').lower() in FORBIDDEN_DRIVER_VALUES:
            out.append('forbidden block driver %s=%s' % (k, v))
    if low in FORBIDDEN_NAMES:
        out.append('forbidden passthrough/escape: %r' % tok)


def _check_drive(name, value, snap_global, rw, cwd, out):
    if name == 'cdrom':
        return
    if name in SIMPLE_DRIVES:
        items = [('file', value)]
        if name == 'pflash':
            items.append(('if', 'pflash'))
    else:
        items = parse_opts(value)
    d = {}
    for k, v in items:
        d[k] = v
    is_pflash = name == 'pflash' or (d.get('if') or '').lower() == 'pflash'
    if name == 'blockdev':
        ro, n = _flag(items, 'read-only')
        if n > 1:
            out.append('-blockdev: duplicate read-only key: %r' % value)
        elif ro is not True:
            out.append('-blockdev must have read-only=on: %r' % value)
        return
    if name in ('drive', 'fsdev', 'virtfs'):
        if (d.get('media') or '').lower() == 'cdrom' and name == 'drive':
            return
    ro, n_ro = _flag(items, 'readonly')
    if name in ('fsdev', 'virtfs'):
        if ro is not True or n_ro > 1:
            out.append('-%s must have readonly=on: %r' % (name, value))
        return
    sn, n_sn = _flag(items, 'snapshot')
    if n_ro > 1 or n_sn > 1:
        out.append('contradictory/duplicate readonly or snapshot keys: %r' % value)
        return
    if ro is True:
        return
    if sn is True or (sn is None and snap_global):
        # Snapshot rule: a writable-flagged drive is only tolerated while its backing
        # file is provably a regular file (after resolving symlinks). /dev nodes are
        # already rejected by the path scan; this also refuses missing paths,
        # directories, fifos, sockets and protocol strings (nbd:, fat:, ...).
        f = d.get('file') or d.get('file.filename') or d.get('filename')
        if f:
            try:
                r = _resolve(f, cwd)
                reg = stat.S_ISREG(_stat(r).st_mode)
            except (OSError, ValueError):
                reg = False
            if not reg:
                out.append('snapshot drive file is not a regular file: -%s %s' % (name, value))
        return
    # writable and not snapshotted
    if is_pflash and rw:
        f = d.get('file') or d.get('file.filename') or d.get('filename')
        if f:
            try:
                r = _resolve(f, cwd)
            except (OSError, ValueError):
                r = None
            if r and any(_under(r, b) for b in rw):
                return
    out.append('writable drive (needs readonly=on or snapshot): -%s %s' % (name, value))


GUI_OPTS = {'vnc': 'VNC server', 'spice': 'SPICE server', 'sdl': 'SDL window',
            'curses': 'curses display', 'gtk': 'GTK window'}


def _check_chardev(value, out):
    """Narrow chardev rule (serial input): only a unix-domain *server* socket with an
    absolute path. Host character devices, ptys, stdio, pipes, files and TCP/UDP/fd sockets are
    rejected; the socket path and logfile still go through the /dev and /proc path scan."""
    items = parse_opts(value)
    if not items:
        out.append('-chardev is missing its backend: %r' % value)
        return
    backend = items[0][0] if items[0][1] is None else None
    # `-chardev socket,id=x,...`: the first bare item is the backend; `backend=` is not a QEMU spelling
    d = dict(items[1:])
    if backend is None:
        out.append('-chardev backend must be the first item: %r' % value)
        return
    if backend != 'socket':
        out.append('-chardev backend %r not allowed (only unix socket): %r' % (backend, value))
        return
    if any(k in d for k in ('host', 'port', 'fd', 'tls-creds', 'websocket', 'reconnect')):
        out.append('-chardev socket must be a unix-domain path, no host/port/fd: %r' % value)
    path = d.get('path')
    if not path or not path.startswith('/'):
        out.append('-chardev socket needs an absolute path=: %r' % value)
    if (d.get('server') or '').lower() not in TRUE:
        out.append('-chardev socket must be server=on: %r' % value)
    if 'abstract' in d:
        out.append('-chardev abstract sockets not allowed: %r' % value)


# Guest-visible or host-visible endpoints. An open monitor/QMP (TCP, telnet, stdio, pty) lets any local
# process, or the guest via a socket, run blockdev-add on a real disk at runtime, which defeats the
# command-line checks above; hostfwd/guestfwd/smb/tftp open host ports or expose host files.
ENDPOINT_OPTS = ('serial', 'monitor', 'qmp', 'debugcon', 'parallel')
ENDPOINT_OK_WORDS = {'none', 'null'}


def _endpoint_problem(opt, val):
    """None if `-opt val` is a safe character-device spec, else a reason."""
    v = val.strip()
    low = v.lower()
    if low in ENDPOINT_OK_WORDS or v in ('/dev/null', 'file:/dev/null'):
        return None            # /dev/null itself is vetted by _scan_token (real 1:3 node)
    if low.startswith('chardev:') and len(v) > 8:
        return None            # a -chardev defined elsewhere on the line (that one is checked separately)
    if low.startswith('file:'):
        path = v[5:].split(',')[0]
        return None if path.startswith('/') else '-%s %s: file path must be absolute' % (opt, val)
    if low.startswith('unix:'):
        path = v[5:].split(',')[0]
        if not path.startswith('/'):
            return '-%s %s: unix socket path must be absolute' % (opt, val)
        return None
    return ('-%s %s: only none, an absolute unix:/file: path or chardev:ID is allowed '
            '(no tcp/telnet/stdio/pty/udp/mon: specs)' % (opt, val))


def _check_endpoints(argv, out):
    for i, tok in enumerate(argv):
        name = _opt_name(tok)
        if name is None:
            continue
        val = argv[i + 1] if i + 1 < len(argv) else None
        if name in ENDPOINT_OPTS:
            if val is None:
                out.append('-%s is missing its value' % name)
            else:
                why = _endpoint_problem(name, val)
                if why:
                    out.append(why)
        elif name == 'mon':
            out.append('-mon not allowed: use -monitor none or an absolute unix socket')
        elif name in ('gdb', 's', 'incoming', 'S'):
            if name != 'S':
                out.append('-%s not allowed (opens a debug/migration port)' % name)
        elif name in ('net', 'nic', 'netdev'):
            if val is None:
                out.append('-%s is missing its value' % name)
                continue
            items = parse_opts(val)
            kind = items[0][0] if items else ''
            keys = {k for k, _ in items}
            if name == 'netdev' and items and items[0][1] is not None:
                kind = (dict(items).get('type') or '').lower()
            if kind not in ('none', 'user'):
                out.append('-%s %s: only none or user (without forwards) is allowed' % (name, val))
            if name == 'net' and kind != 'none':
                out.append('-net %s: use -nic none or -nic user' % val)
            bad = keys & {'hostfwd', 'guestfwd', 'smb', 'tftp'}
            if bad:
                out.append('-%s %s: %s exposes a host port or host files' % (name, val, ','.join(sorted(bad))))


def _check_headless(argv, out):
    """Agents never open GUI windows: require -display none or -nographic and
    reject every other display/remote-display option."""
    headless = False
    for i, tok in enumerate(argv):
        name = _opt_name(tok)
        if name == 'nographic':
            headless = True
        elif name == 'display':
            val = argv[i + 1] if i + 1 < len(argv) else None
            if val is not None and val.strip().lower() == 'none':
                headless = True
            else:
                out.append('-display %s not allowed: only "-display none"' % (
                    'is missing its value' if val is None else repr(val)))
        elif name in GUI_OPTS:
            out.append('-%s not allowed (%s): agents never open GUI windows' % (
                name, GUI_OPTS[name]))
    if not headless:
        out.append('no explicit headless display: pass "-display none" (or -nographic)')


def check(argv, rw_dirs=(), cwd=None):
    """Return a list of violation strings; empty list means the argv is safe."""
    out = []
    cwd = cwd or os.getcwd()
    argv = list(argv)
    if not argv:
        return ['empty argv']
    if not all(isinstance(t, str) for t in argv):
        return ['non-string argument in argv']
    try:
        rw = [_resolve(d, cwd) for d in rw_dirs if d]
    except (OSError, ValueError):
        rw = []
    snap_global = any(_opt_name(t) == 'snapshot' for t in argv)
    for i, tok in enumerate(argv):
        prev = _opt_name(argv[i - 1]) if i else None
        _scan_token(tok, cwd, out, sink=prev in SINK_OPTS)
        name = _opt_name(tok)
        if name is None:
            continue
        if name in FORBIDDEN_OPTS:
            out.append('-%s not allowed: %s' % (name, FORBIDDEN_OPTS[name]))
        if name == 'chardev':
            if i + 1 >= len(argv):
                out.append('-chardev is missing its value')
            else:
                _check_chardev(argv[i + 1], out)
        if name in SIMPLE_DRIVES or name in ('drive', 'blockdev', 'cdrom',
                                              'fsdev', 'virtfs'):
            if i + 1 >= len(argv):
                out.append('-%s is missing its value' % name)
            else:
                _check_drive(name, argv[i + 1], snap_global, rw, cwd, out)
    _check_headless(argv, out)
    _check_endpoints(argv, out)
    seen, res = set(), []
    for m in out:
        if m not in seen:
            seen.add(m)
            res.append(m)
    return res


def assert_safe(argv, rw_dirs=(), cwd=None):
    problems = check(argv, rw_dirs, cwd)
    if problems:
        raise GuardError('; '.join(problems))


def main(args):
    rw = [e for e in [os.environ.get('AXV_RUN_DIR')] if e]
    argv = None
    i = 0
    while i < len(args):
        if args[i] == '--rw-dir' and i + 1 < len(args):
            rw.append(args[i + 1])
            i += 2
        elif args[i] == '--':
            argv = args[i + 1:]
            break
        else:
            argv = args[i:]
            break
    if not argv:
        sys.stderr.write('usage: guard.py [--rw-dir DIR]... [--] qemu ARGS...\n')
        return 2
    problems = check(argv, rw)
    if problems:
        for p in problems:
            sys.stderr.write('guard: REJECTED: %s\n' % p)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
