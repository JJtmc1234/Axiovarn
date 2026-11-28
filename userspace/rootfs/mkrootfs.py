#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Axiovarn initramfs builder: manifest -> cpio newc ("070701"). No root needed.

Usage: mkrootfs.py [--manifest M] [--root REPO] [--out FILE] [--allow-missing]
Missing required inputs are an error unless --allow-missing (then listed loudly).
Output is deterministic: sorted, uid/gid 0, mtime 0, sequential inodes.
"""
import argparse, os, stat, sys

def entry(ino, name, mode, nlink, data=b"", rdev=(0, 0)):
    nm = name.encode() + b"\0"
    hdr = "070701" + "".join("%08X" % v for v in (
        ino, mode, 0, 0, nlink, 0, len(data), 0, 0, rdev[0], rdev[1], len(nm), 0))
    out = hdr.encode() + nm
    out += b"\0" * (-len(out) % 4)
    out += data
    out += b"\0" * (-len(data) % 4)
    return out

def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument("--manifest", default=os.path.join(here, "layout.manifest"))
    ap.add_argument("--root", default=os.path.abspath(os.path.join(here, "..", "..")))
    ap.add_argument("--out")
    ap.add_argument("--listing", help="also write a listing of every packed entry (for verify.sh)")
    ap.add_argument("--allow-missing", action="store_true")
    a = ap.parse_args()
    out = a.out or os.path.join(a.root, "build", "rootfs", "initramfs.cpio")
    ents, missing, srcs = {}, [], {}

    def add(path, mode, data=b"", rdev=(0, 0)):
        if path in ents:
            sys.exit("duplicate entry: " + path)
        ents[path] = (mode, data, rdev)

    for n, line in enumerate(open(a.manifest), 1):
        f = line.split("#", 1)[0].split()
        if not f:
            continue
        try:
            k = f[0]
            if k == "dir":
                add(f[1], stat.S_IFDIR | int(f[2], 8))
            elif k in ("file", "optfile"):
                s = os.path.join(a.root, f[3])
                if os.path.isfile(s):
                    add(f[1], stat.S_IFREG | int(f[2], 8), open(s, "rb").read())
                    srcs[f[1]] = os.path.abspath(s)
                elif k == "file":
                    missing.append(f[3])
            elif k == "glob":
                d = os.path.join(a.root, f[3])
                if os.path.isdir(d):
                    for nme in sorted(os.listdir(d)):
                        p = os.path.join(d, nme)
                        if os.path.isfile(p):
                            add(f[1].rstrip("/") + "/" + nme, stat.S_IFREG | int(f[2], 8), open(p, "rb").read())
                            srcs[f[1].rstrip("/") + "/" + nme] = os.path.abspath(p)
            elif k == "sym":
                add(f[1], stat.S_IFLNK | 0o777, f[2].encode())
            elif k == "node":
                t = stat.S_IFCHR if f[3] == "c" else stat.S_IFBLK
                add(f[1], t | int(f[2], 8), rdev=(int(f[4]), int(f[5])))
            else:
                sys.exit("%s:%d: unknown kind %s" % (a.manifest, n, k))
        except (IndexError, ValueError):
            sys.exit("%s:%d: malformed: %s" % (a.manifest, n, line.strip()))

    if missing:
        for m in missing:
            print("MISSING required input: " + m, file=sys.stderr)
        if not a.allow_missing:
            sys.exit("refusing to build an incomplete image (use --allow-missing for a partial one)")
        print("WARNING: PARTIAL image, %d required inputs missing" % len(missing), file=sys.stderr)

    for p in ents:  # every parent must be a declared dir
        par = os.path.dirname(p)
        if par != "/" and par not in ents:
            sys.exit("no parent dir declared for " + p)
    blob = bytearray()
    ino = 1
    for p in sorted(ents):
        mode, data, rdev = ents[p]
        nm = "." if p == "/" else p.lstrip("/")
        blob += entry(ino, nm, mode, 2 if stat.S_ISDIR(mode) else 1, data, rdev)
        ino += 1
    blob += entry(0, "TRAILER!!!", 0, 1)
    blob += b"\0" * (-len(blob) % 512)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    open(out, "wb").write(bytes(blob))
    print("wrote %s: %d entries, %d bytes" % (out, len(ents), len(blob)))
    if a.listing:
        nf = sum(1 for m, _, _ in ents.values() if stat.S_ISREG(m))
        with open(a.listing, "w") as lf:
            lf.write("# axv-rootfs-listing entries=%d files=%d\n" % (len(ents), nf))
            for p in sorted(ents):
                mode, data, rdev = ents[p]
                if stat.S_ISREG(mode): lf.write("file %s %o %s\n" % (p, mode & 0o7777, srcs[p]))
                elif stat.S_ISLNK(mode): lf.write("sym %s %o %s\n" % (p, mode & 0o7777, data.decode()))
                elif stat.S_ISDIR(mode): lf.write("dir %s %o -\n" % (p, mode & 0o7777))
                else: lf.write("node %s %o -\n" % (p, mode & 0o7777))

main()
