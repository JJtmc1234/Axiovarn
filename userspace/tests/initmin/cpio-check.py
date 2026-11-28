#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Hand-written cpio newc parser: cpio-check.py ARCHIVE EXPECTED_NAME EXPECTED_FILE.
Checks magic, 4-byte alignment, mode, nlink, namesize, filesize, data == EXPECTED_FILE, trailer, nothing after it."""
import sys
a = open(sys.argv[1], "rb").read(); want = open(sys.argv[3], "rb").read(); wname = sys.argv[2].encode()
def up(n): return (n + 3) & ~3
def ent(o):
    assert a[o:o+6] == b"070701", "bad magic at %d" % o
    f = [int(a[o+6+8*i:o+14+8*i], 16) for i in range(13)]
    ino, mode, uid, gid, nlink, mt, fs, _, _, _, _, ns, ck = f
    nm = a[o+110:o+110+ns]; assert nm.endswith(b"\0"), "name not NUL terminated"
    d = up(o + 110 + ns); return mode, nlink, ns, fs, nm[:-1], d, up(d + fs)
mode, nlink, ns, fs, name, d, nxt = ent(0)
assert name == wname, name; assert mode == 0o100755, oct(mode); assert nlink == 1
assert a[d:d+fs] == want and fs == len(want), "data mismatch"
mode2, _, _, fs2, name2, _, end = ent(nxt)
assert name2 == b"TRAILER!!!" and fs2 == 0, name2
assert end == len(a), "trailing bytes: %d vs %d" % (end, len(a))
print("cpio-check OK: %s mode=%o size=%d, trailer ok, total %d bytes, 4-aligned" % (name.decode(), mode, fs, len(a)))
