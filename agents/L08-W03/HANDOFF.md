# L08-W03 HANDOFF
supervise.py done: exit 0/124/125/126 (128+N on signal to supervisor), process-group teardown, PR_SET_PDEATHSIG, <run-dir>/supervise.json, --ok-codes (for isa-debug-exit), --grace.
Tests: python -m unittest tests/boot/test_supervise.py
Not done: reset-loop detection (W13 owns, plan says 126 for it; supervisor only sees process exit).
