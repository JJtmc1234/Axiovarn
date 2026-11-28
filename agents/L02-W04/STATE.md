# L02-W04 STATE

- Task: T002 scripts/axmenuconfig.py (curses UI + list mode) on W03's axconfig API
- Status: REVIEW-ready against a STUB API. NOT yet run against W03's real axconfig.py (not on any branch when checked).
- CLI: axmenuconfig.py [--config .config] [--kconfig Kconfig] [--list]. Exit 0 ok, 1 error (stderr msg), 2 bad usage.
- Tests: cd tests/make && python3 -m unittest test_axmenuconfig (5 pass: list mode, edit logic, no-tty, load error, real pty curses drive with toggle+save+quit, all with stub)
- Open: W03 has not confirmed the API names (see proposal sent to L02-W03). Integration with real axconfig + real Kconfig pending.
- Owned: scripts/axmenuconfig.py, tests/make/test_axmenuconfig.py
