#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""genconfig.py - turn .config into build/config.mk and build/generated/ax/autoconf.h.

Usage: genconfig.py [--config .config] [--mk build/config.mk]
                    [--header build/generated/ax/autoconf.h] [--check] [--force]

Outputs (contract from T002-PLAN; CLI shape matches W01's Makefile rule):
  --mk      config.mk    CONFIG_FOO=y|n|123|"str"  (make-includable)
  --header  autoconf.h   #define CONFIG_FOO 1 ...  (kernel: -include ax/autoconf.h)

Output order: sorted by symbol name (byte order), so reordering .config changes nothing.
Staleness: Make decides when to run us (outputs depend on .config). We rewrite an
output ONLY when its content changes, so mtimes stay stable and a .config edit that
does not change the generated content does not recompile the kernel. (Make will then
re-run this cheap script on each invocation until .config is older than the outputs;
that is harmless.) Writes are atomic (temp file + rename), so concurrent runs from
`make -j` (two targets, one recipe) cannot leave a half-written file.
--check exits 1 if an output is missing or differs (writes nothing); --force rewrites.
Exit codes: 0 ok, 1 --check stale, 2 any error (missing/invalid .config, write failure).
Ints: decimal (no leading zeros) or 0x hex, range -(2^63-1)..2^64-1; values above 2^63-1 get a ULL suffix.
"""
import argparse
import os
import re
import sys
import tempfile

NAME_RE = re.compile(r'^CONFIG_([A-Z0-9_]+)$')
UNSET_RE = re.compile(r'^#\s*CONFIG_([A-Z0-9_]+) is not set\s*$')
# decimal without leading zeros (010 is ambiguous: octal in C, decimal elsewhere) or hex
INT_RE = re.compile(r'^-?(0[xX][0-9a-fA-F]+|0|[1-9][0-9]*)$')
INT_MIN, INT_MAX = -(2 ** 63 - 1), 2 ** 64 - 1


class ConfigError(Exception):
    pass


def parse_string(val, where):
    if len(val) < 2 or val[0] != '"' or val[-1] != '"':
        raise ConfigError('%s: unterminated or unquoted string: %s' % (where, val))
    out, i, body = [], 0, val[1:-1]
    while i < len(body):
        c = body[i]
        if c == '\\':
            i += 1
            if i >= len(body) or body[i] not in '"\\':
                raise ConfigError('%s: only \\" and \\\\ escapes are allowed' % where)
            c = body[i]
        elif c == '"':
            raise ConfigError('%s: unescaped quote inside string' % where)
        out.append(c)
        i += 1
    return ''.join(out)


def parse_config(path):
    """Return ordered list of (name, kind, value); kind in bool/int/str."""
    items, seen = [], {}
    with open(path, encoding='utf-8') as f:
        for n, raw in enumerate(f, 1):
            line = raw.rstrip('\n').strip()
            where = '%s:%d' % (path, n)
            if not line:
                continue
            m = UNSET_RE.match(line)
            if m:
                name, kind, value = m.group(1), 'bool', False
            elif line.startswith('#'):
                continue
            else:
                if '=' not in line:
                    raise ConfigError('%s: expected CONFIG_NAME=value: %s' % (where, line))
                key, val = line.split('=', 1)
                m = NAME_RE.match(key.strip())
                if not m:
                    raise ConfigError('%s: bad option name: %s' % (where, key))
                name, val = m.group(1), val.strip()
                if val == 'y':
                    kind, value = 'bool', True
                elif val == 'n':
                    kind, value = 'bool', False
                elif val.startswith('"'):
                    kind, value = 'str', parse_string(val, where)
                elif INT_RE.match(val):
                    kind, value = 'int', int(val, 0)
                    if not INT_MIN <= value <= INT_MAX:
                        raise ConfigError('%s: CONFIG_%s out of range (%d..%d): %s'
                                          % (where, name, INT_MIN, INT_MAX, val))
                elif re.match(r'^-?0[0-9]+$', val):
                    raise ConfigError('%s: CONFIG_%s: leading zeros are not allowed (use decimal or 0x hex): %s'
                                      % (where, name, val))
                else:
                    raise ConfigError('%s: bad value for CONFIG_%s: %s' % (where, name, val))
            if name in seen:
                raise ConfigError('%s: CONFIG_%s already set at line %d' % (where, name, seen[name]))
            seen[name] = n
            items.append((name, kind, value))
    return items


def c_string(s):
    def esc(c):
        if ord(c) < 32 or ord(c) == 127:
            return '\\%03o' % ord(c)  # 3-digit octal: unlike \x it cannot swallow a following hex digit
        if c in '"\\?':  # '\?' is a valid C escape and never forms a trigraph under -std=c11
            return '\\' + c
        return c
    return '"' + ''.join(esc(c) for c in s) + '"'


def mk_string(s):
    if '\n' in s or '\r' in s:
        raise ConfigError('string values with newlines cannot go in config.mk')
    # make metacharacters: '$' would expand (even run $(shell ...)), '#' starts a comment
    v = s.replace('\\', '\\\\').replace('"', '\\"').replace('$', '$$')
    # make halves backslash runs before '#' and a final odd one escapes it: double the run, add one
    v = re.sub(r'(\\*)#', lambda m: m.group(1) * 2 + '\\#', v)
    return '"' + v + '"'


def render(items):
    hdr = '# Generated by scripts/genconfig.py from .config. Do not edit.\n'
    mk = [hdr]
    h = ['/* Generated by scripts/genconfig.py from .config. Do not edit. */\n',
         '#ifndef AX_AUTOCONF_H\n#define AX_AUTOCONF_H\n\n']
    # sorted by name in plain byte order (ASCII, locale-independent): .config order never matters
    for name, kind, value in sorted(items, key=lambda it: it[0].encode('ascii')):
        if kind == 'bool':
            mk.append('CONFIG_%s=%s\n' % (name, 'y' if value else 'n'))
            h.append('#define CONFIG_%s 1\n' % name if value else '/* CONFIG_%s is not set */\n' % name)
        elif kind == 'int':
            mk.append('CONFIG_%s=%d\n' % (name, value))
            h.append('#define CONFIG_%s %d%s\n' % (name, value, 'ULL' if value > 2 ** 63 - 1 else ''))
        else:
            mk.append('CONFIG_%s=%s\n' % (name, mk_string(value)))
            h.append('#define CONFIG_%s %s\n' % (name, c_string(value)))
    h.append('\n#endif /* AX_AUTOCONF_H */\n')
    return ''.join(mk), ''.join(h)


def read_or_none(path):
    try:
        with open(path, encoding='utf-8') as f:
            return f.read()
    except FileNotFoundError:
        return None


def atomic_write(path, text):
    d = os.path.dirname(path) or '.'
    os.makedirs(d, exist_ok=True)
    fd, tmp = tempfile.mkstemp(dir=d, prefix='.genconfig.')
    try:
        with os.fdopen(fd, 'w', encoding='utf-8') as f:
            f.write(text)
        umask = os.umask(0)
        os.umask(umask)
        os.chmod(tmp, 0o666 & ~umask)  # mkstemp gives 0600; honour the umask like other build files
        os.replace(tmp, path)
    except BaseException:
        if os.path.exists(tmp):
            os.unlink(tmp)
        raise


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--config', default='.config')
    ap.add_argument('--mk', default='build/config.mk')
    ap.add_argument('--header', default='build/generated/ax/autoconf.h')
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--force', action='store_true')
    a = ap.parse_args(argv)

    if not os.path.isfile(a.config):
        print('genconfig: %s not found; run `make defconfig` first' % a.config, file=sys.stderr)
        return 2
    try:
        mk, h = render(parse_config(a.config))
    except ConfigError as e:
        print('genconfig: error: %s' % e, file=sys.stderr)
        return 2
    except UnicodeDecodeError as e:
        print('genconfig: error: %s is not valid UTF-8 (%s)' % (a.config, e.reason), file=sys.stderr)
        return 2
    except OSError as e:
        print('genconfig: error: cannot read %s: %s' % (a.config, e.strerror), file=sys.stderr)
        return 2

    targets = [(a.mk, mk), (a.header, h)]
    stale = [p for p, t in targets if read_or_none(p) != t]
    if a.check:
        for p in stale:
            print('genconfig: stale or missing: %s' % p, file=sys.stderr)
        return 1 if stale else 0
    try:
        for p, t in targets:
            if a.force or p in stale:
                atomic_write(p, t)
    except OSError as e:
        print('genconfig: cannot write %s: %s' % (e.filename or '?', e.strerror), file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except Exception as e:  # never a traceback; rc 1 is reserved for --check "stale"
        print('genconfig: error: internal error: %r' % (e,), file=sys.stderr)
        sys.exit(2)
