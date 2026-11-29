# SPDX-License-Identifier: MIT
# Mutation runner for xhci_core (W05): applies each mutant of muts.txt (format by L01-W13) in place, builds and runs the
# three MOCK tests, restores the files with git. Output: one line per mutant. Binaries/logs only under $WORK.
import subprocess, sys, os
R = os.getcwd(); W = os.environ["WORK"]; MUTS = sys.argv[1]
F = {"hdr": "kernel/drivers/usb/xhci_core.h", "core": "kernel/drivers/usb/xhci_core.c", "regs": "kernel/drivers/usb/xhci_regs.h"}
ND = R + "/tests/host/xhci/nodump.h"
CF = ["clang", "-std=gnu11", "-w", "-O0", "-include", ND, "-Ikernel/include", "-Ikernel/drivers/usb", "-Itests/host/xhci", "-Itests/host/dma", "-Itests/host/pci"]
T = "tests/host/xhci/"; FK = [T + "fakexhci.c", "tests/host/dma/fake_phys.c"]
JOBS = [("A", [T + "test_xhci_core.c"], []), ("B", [T + "test_xhci_core_fx.c"] + FK, []),
        ("C", [T + "test_xhci_core_review.c"] + FK, ["-DW13_STRONG_RINGS"]),
        ("D", [T + "test_xhci_core.c"], ["-DXHCI_TEST_NOPORT"])]
def run():
    res = {}
    for n, srcs, extra in JOBS:
        exe = W + "/bin_" + n
        c = subprocess.run(CF + extra + srcs + ["kernel/drivers/usb/xhci_core.c", "-o", exe], capture_output=True, text=True)
        if c.returncode: res[n] = "CE"; continue
        try:
            r = subprocess.run(["timeout", "20", exe], capture_output=True, text=True)
            res[n] = "ok" if r.returncode == 0 else "KILL"
        except Exception: res[n] = "ERR"
    return res
base = run(); print("baseline", base, flush=True)
if any(v != "ok" for v in base.values()): sys.exit(1)
surv = kill = ce = nomatch = 0
for blk in open(MUTS).read().split("\n@@\n"):
    blk = blk.strip("\n")
    if not blk: continue
    name, f, old, new = blk.split("|||")
    old = old.replace("\\n", "\n"); new = new.replace("\\n", "\n")
    p = F[f]; s = open(p).read()
    if old not in s: print("NOMATCH  ", name, flush=True); nomatch += 1; continue
    open(p, "w").write(s.replace(old, new, 1))
    try: r = run()
    finally: subprocess.run(["git", "checkout", "-q", "--", p])
    if "CE" in r.values(): print("CE       ", name, flush=True); ce += 1
    elif all(v == "ok" for v in r.values()): print("SURVIVED ", name, flush=True); surv += 1
    else: print("killed   ", name, "".join(k for k, v in r.items() if v != "ok"), flush=True); kill += 1
print("TALLY killed=%d survived=%d compile-error=%d nomatch=%d" % (kill, surv, ce, nomatch), flush=True)
