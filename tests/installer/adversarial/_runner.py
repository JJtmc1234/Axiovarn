#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Shared runner for the T015 adversarial suites.

Rule (L09): a skipped test is NOT a pass. Any skip makes the run print SKIPPED loudly and
exit 1, unless --allow-skip (or ALLOW_SKIP=1) is given for a deliberate partial run, in
which case the summary still says PARTIAL and the skip count.
"""
import os, sys, unittest

def allow_skip():
    if "--allow-skip" in sys.argv:
        sys.argv.remove("--allow-skip")
        os.environ["ALLOW_SKIP"] = "1"
    return os.environ.get("ALLOW_SKIP") == "1"

def main(module="__main__"):
    allowed = allow_skip()
    prog = unittest.TestProgram(module=module, argv=sys.argv, exit=False, verbosity=2,
                                testRunner=unittest.TextTestRunner(verbosity=2))
    r = prog.result
    if r.testsRun == 0:     # zero tests is an error, never a pass (L09 rule)
        print("*** ZERO TESTS RAN: this is an ERROR, not a pass ***", file=sys.stderr)
        sys.exit(1)
    ok = r.wasSuccessful()
    if r.skipped:
        print("\n*** SKIPPED %d TEST(S): THIS IS NOT A PASS ***" % len(r.skipped), file=sys.stderr)
        for t, why in r.skipped:
            print("    skipped: %s (%s)" % (t.id(), why), file=sys.stderr)
        if not allowed:
            print("*** failing the run; use --allow-skip only for a deliberate partial run ***", file=sys.stderr)
            sys.exit(1)
        print("*** PARTIAL RUN (--allow-skip) ***", file=sys.stderr)
    sys.exit(0 if ok else 1)
