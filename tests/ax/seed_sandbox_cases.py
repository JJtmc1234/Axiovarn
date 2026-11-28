#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Seed cases for tests/ax/test_client_sandbox.py (W01 ad hoc script, host-run 38/38).
Not a unittest and not named test_*, so tests/ax/run.sh does not run it.
Usage: python3 -I tests/ax/seed_sandbox_cases.py tools/ax/axsandbox.py"""
import importlib.util, os, sys, tempfile, shutil
spec=importlib.util.spec_from_file_location("axsandbox", sys.argv[1]); m=importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
base=tempfile.mkdtemp(prefix="w01-", dir=os.environ.get("AX_TEST_TMP") or os.path.expanduser("~/.cache/axiovarn/ax-tests"))
ok=fail=0
def expect(name, exc, fn):
    global ok, fail
    try: r=fn()
    except m.SandboxError as e:
        if exc: ok+=1; print("PASS",name,"-> refused:",str(e)[:60])
        else: fail+=1; print("FAIL",name,"unexpected refusal",e)
        return
    except Exception as e:
        fail+=1; print("FAIL",name,"wrong exception",type(e),e); return
    if exc: fail+=1; print("FAIL",name,"not refused, got",r)
    else: ok+=1; print("PASS",name,"->",r)
try:
    root=os.path.join(base,"root"); outside=os.path.join(base,"outside"); os.makedirs(outside)
    expect("host root", True, lambda: m.Sandbox("/"))
    expect("host root //", True, lambda: m.Sandbox("//"))
    os.symlink("/", os.path.join(base,"rootlink"))
    expect("symlink to /", True, lambda: m.Sandbox(os.path.join(base,"rootlink")))
    os.makedirs(root)
    expect("no marker", True, lambda: m.Sandbox(root))
    expect("init ok", False, lambda: m.init_root(root))
    expect("init idempotent", False, lambda: m.init_root(root))
    sb=m.Sandbox(root)
    r=sb.root
    expect("relative", False, lambda: sb.resolve("etc/ax/ax.conf"))
    expect("dot", False, lambda: sb.resolve("."))
    expect("dotdot", True, lambda: sb.resolve("../x"))
    expect("dotdot inside", True, lambda: sb.resolve("a/../b"))
    expect("abs outside", True, lambda: sb.resolve("/etc/passwd"))
    expect("abs inside", False, lambda: sb.resolve(r+"/var/x"))
    expect("abs inside dotdot", True, lambda: sb.resolve(r+"/../outside"))
    expect("nul", True, lambda: sb.resolve("a\0b"))
    expect("backslash", True, lambda: sb.resolve("a\\b"))
    os.symlink(outside, os.path.join(r,"esc"))
    expect("symlink dir escape", True, lambda: sb.resolve("esc/file"))
    expect("symlink last escape", True, lambda: sb.resolve("esc"))
    os.symlink("/etc/passwd", os.path.join(r,"abslink"))
    expect("abs symlink", True, lambda: sb.resolve("abslink"))
    os.symlink("../outside", os.path.join(r,"rel"))
    expect("rel symlink escape", True, lambda: sb.resolve("rel/x"))
    os.makedirs(os.path.join(r,"d")); os.symlink("d", os.path.join(r,"ok"))
    expect("inside symlink", False, lambda: sb.resolve("ok/f"))
    os.symlink("loop2", os.path.join(r,"loop1")); os.symlink("loop1", os.path.join(r,"loop2"))
    expect("loop", True, lambda: sb.resolve("loop1/x"))
    expect("check_link ok", False, lambda: sb.check_link("l","d/x"))
    expect("check_link abs out", True, lambda: sb.check_link("l","/etc"))
    expect("check_link up", True, lambda: sb.check_link("l","../../x"))
    expect("rooted leading slash", False, lambda: sb.resolve(m.rooted("/var/lib/ax/db")))
    expect("raw leading slash", True, lambda: sb.resolve("/var/lib/ax/db"))
    # file ops
    with sb.open_write_atomic("var/lib/ax/db/a/AXINFO") as f: f.write(b"hi")
    expect("read", False, lambda: sb.read_text("var/lib/ax/db/a/AXINFO"))
    try:
        with sb.open_write_atomic("var/lib/ax/db/b") as f: f.write(b"x"); raise ValueError("boom")
    except ValueError: pass
    expect("no temp left", False, lambda: [n for n in sb.listdir("var/lib/ax/db") if n.startswith(".")] == [])
    sb.makedirs("t"); sb.rename("t","u"); expect("rename dir", False, lambda: sb.isdir("u"))
    sb.rmtree("var"); expect("rmtree", False, lambda: sb.exists("var"))
    expect("rmtree root", True, lambda: sb.rmtree("."))
    expect("rmtree marker", True, lambda: sb.rmtree(".ax-root"))
    expect("write via escape link", True, lambda: sb.open_write_atomic("esc/pwn").__enter__())
    expect("escape file not created", False, lambda: os.listdir(outside)==[])
    # root swap
    sw=os.path.join(base,"swap"); os.makedirs(sw); m.init_root(sw); s2=m.Sandbox(sw)
    os.rename(sw, sw+".old"); os.symlink(outside, sw)
    expect("root swapped", True, lambda: s2.resolve("x"))
    # marker removal
    os.remove(os.path.join(r,".ax-root")); expect("marker removed", True, lambda: sb.resolve("x"))
    # non-empty unmarked dir
    ne=os.path.join(base,"ne"); os.makedirs(ne); open(os.path.join(ne,"f"),"w").close()
    expect("init non-empty", True, lambda: m.init_root(ne))
    expect("init /", True, lambda: m.init_root("/"))
finally:
    shutil.rmtree(base, ignore_errors=True)
print("passed",ok,"failed",fail); sys.exit(1 if fail else 0)
