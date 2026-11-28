#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Tiny independent FDT reader for tests/aarch64/run.sh (not the kernel's reader).

  fdt_tool.py pl011 DTB                 print the pl011 node's first reg base as 0x%016x
  fdt_tool.py patch DTB OUT NEWBASE     copy DTB to OUT with that base replaced (negative control N1)


Only #address-cells = #size-cells = 2 is handled (QEMU virt root); anything else is an error.
Run as `python3 -I`.
"""
import struct
import sys


def walk(blob):
    magic, total, off_struct, off_strings = struct.unpack('>IIII', blob[:16])
    if magic != 0xd00dfeed:
        raise SystemExit('bad magic')
    size_struct = struct.unpack('>I', blob[0x24:0x28])[0]
    p, end = off_struct, off_struct + size_struct
    stack = []            # per node: [name, address_cells, size_cells]
    while p < end:
        tok = struct.unpack('>I', blob[p:p + 4])[0]
        p += 4
        if tok == 1:
            e = blob.index(b'\0', p)
            stack.append([blob[p:e].decode(), 2, 1])
            p = (e + 1 + 3) & ~3
        elif tok == 2:
            stack.pop()
        elif tok == 3:
            ln, noff = struct.unpack('>II', blob[p:p + 8])
            p += 8
            ne = blob.index(b'\0', off_strings + noff)
            name = blob[off_strings + noff:ne].decode()
            yield stack, name, p, ln
            p = (p + ln + 3) & ~3
        elif tok in (4,):
            continue
        elif tok == 9:
            break
        else:
            raise SystemExit('bad token %d' % tok)


def find_pl011(blob):
    props = {}      # node path -> {prop name: (offset, length)}
    parent_cells = {}
    for stack, name, off, ln in walk(blob):
        path = '/'.join(s[0] for s in stack)
        data = blob[off:off + ln]
        if name == '#address-cells':
            stack[-1][1] = struct.unpack('>I', data)[0]
        elif name == '#size-cells':
            stack[-1][2] = struct.unpack('>I', data)[0]
        props.setdefault(path, {})[name] = (off, ln)
        if len(stack) >= 2:
            parent_cells[path] = (stack[-2][1], stack[-2][2])
    for path, pr in props.items():
        if 'compatible' in pr and 'reg' in pr:
            co, cl = pr['compatible']
            if b'arm,pl011\0' in blob[co:co + cl]:
                off, ln = pr['reg']
                # parent cells are final only after the whole walk: re-read them now
                ac, sc = parent_cells.get(path, (2, 1))
                if (ac, sc) != (2, 2) or ln < 16:
                    raise SystemExit('unsupported cells %d/%d' % (ac, sc))
                return off, struct.unpack('>Q', blob[off:off + 8])[0]
    raise SystemExit('no pl011 node')


def main(a):
    if len(a) == 3 and a[1] == 'pl011':
        print('0x%016x' % find_pl011(open(a[2], 'rb').read())[1])
    elif len(a) == 5 and a[1] == 'patch':
        blob = bytearray(open(a[2], 'rb').read())
        off, _ = find_pl011(bytes(blob))
        blob[off:off + 8] = struct.pack('>Q', int(a[4], 0))
        open(a[3], 'wb').write(blob)
    else:
        raise SystemExit(__doc__)


main(sys.argv)
