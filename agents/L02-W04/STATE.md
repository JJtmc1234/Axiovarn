# L02-W04 STATE

- Task: T002 scripts/axmenuconfig.py (curses UI + list mode) on W03's axconfig API
- Status: REVIEW. Adapted to real axconfig (W03 b104021: parse, Config, entries, set, modified, write).
- CLI: axmenuconfig.py [--config .config] [--kconfig Kconfig] [--list]. Exit 0 ok, 1 error (stderr), 2 bad usage.
- Verified (real axconfig.py b104021 copied into ~/.cache/axiovarn/L02-W04/tree, no stubs): 9 tests in tests/make/test_axmenuconfig.py, incl. real-pty curses runs (toggle+save, int edit+discard, W02 Kconfig 54ceef8 open+save+quit) and no-tty subprocess. 
- NOT verified: `source "kernel/*/Kconfig"` glob (not landed); `make menuconfig` end to end (W01 Makefile); help screen and PgUp/PgDn only by code reading; visual layout on a real terminal.
- Note: scripts/axconfig.py is not on my branch; tests import it from the same tree, so they pass once merged with agent/L02-W03.
- Scratch lives in ~/.cache/axiovarn/L02-W04 (not /tmp).
