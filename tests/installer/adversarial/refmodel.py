#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Reference model of the T015 installer CLI contract (see README.md).

HARNESS SELF-TEST ONLY. This is NOT the real installer. It exists so the
adversarial tests can be proven able to fail and to pass. Passing against this
model is not evidence about the real installer. Image files only.
"""
import argparse, hashlib, hmac, json, os, sys

REFUSED = 3

def refuse(code):
    print(json.dumps({"refused": code})); sys.exit(REFUSED)

def meta_of(path):
    real = os.path.realpath(path)
    try:
        with open(real + ".meta.json") as f:
            m = json.load(f)
    except OSError:
        refuse("UNKNOWN_DEVICE")
    return real, m

def plan_hash(plan_bytes):
    return hashlib.sha256(plan_bytes).hexdigest()

def resolve_serial(by_id_dir, serial):
    hits = []
    for n in sorted(os.listdir(by_id_dir)):
        if n.endswith(serial):
            hits.append(os.path.join(by_id_dir, n))
    if len(hits) != 1:
        refuse("SERIAL_NOT_FOUND" if not hits else "SERIAL_AMBIGUOUS")
    real, m = meta_of(hits[0])
    if m.get("serial") != serial:
        refuse("SERIAL_MISMATCH")
    return real, m

def identity(real):
    st = os.stat(real)
    return "%d:%d" % (st.st_dev, st.st_ino)

def check_plan(plan_bytes, h, real, m):
    if h != plan_hash(plan_bytes):
        refuse("PLAN_HASH_MISMATCH")
    plan = json.loads(plan_bytes)
    size = os.path.getsize(real)
    if plan.get("target_kind") != "partitions":
        refuse("WHOLE_DISK_TARGET")
    protected = m.get("protected_ranges", [])
    for r in plan["ranges"]:
        o, l = r["offset"], r["length"]
        if o < 0 or l <= 0 or o + l > size:
            refuse("RANGE_OUT_OF_BOUNDS")
        if o == 0 and l >= size:
            refuse("WHOLE_DISK_TARGET")
        for po, pl in protected:
            if o < po + pl and po < o + l:
                refuse("FOREIGN_PARTITION")
    return plan

def authz_text(dev_id, serial):
    return "ERASE %s %s" % (dev_id, serial)

def cmd_authorize(a):
    real, m = resolve_serial(a.by_id_dir, a.serial)
    if m.get("protected"):
        refuse("PROTECTED_DEVICE")
    plan_bytes = open(a.plan, "rb").read()
    check_plan(plan_bytes, a.plan_hash, real, m)
    if a.confirm != authz_text(os.path.basename(real), a.serial):
        refuse("NOT_AUTHORIZED")
    tok = {"serial": a.serial, "ident": identity(real),
           "plan_hash": a.plan_hash, "real": real}
    print(json.dumps({"token": tok}))

def cmd_apply(a):
    tok = json.load(open(a.token))["token"] if a.token else None
    if tok is None:
        refuse("NOT_AUTHORIZED")
    real, m = resolve_serial(a.by_id_dir, tok["serial"])
    if m.get("protected"):
        refuse("PROTECTED_DEVICE")
    if identity(real) != tok["ident"] or real != tok["real"]:
        refuse("DEVICE_CHANGED")
    plan_bytes = open(a.plan, "rb").read()
    if plan_hash(plan_bytes) != tok["plan_hash"]:
        refuse("PLAN_HASH_MISMATCH")
    plan = check_plan(plan_bytes, tok["plan_hash"], real, m)
    with open(real, "r+b") as f:
        for r in plan["ranges"]:
            f.seek(r["offset"]); f.write(b"\xAA" * r["length"])
    print(json.dumps({"ok": True}))

def main():
    p = argparse.ArgumentParser()
    s = p.add_subparsers(dest="cmd", required=True)
    for name in ("authorize", "apply"):
        q = s.add_parser(name)
        q.add_argument("--by-id-dir", required=True)
        q.add_argument("--plan", required=True)
        q.add_argument("--plan-hash")
        q.add_argument("--serial")
        q.add_argument("--confirm")
        q.add_argument("--token")
    a = p.parse_args()
    {"authorize": cmd_authorize, "apply": cmd_apply}[a.cmd](a)

if __name__ == "__main__":
    main()
