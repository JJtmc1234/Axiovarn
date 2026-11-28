# L02-W04 HANDOFF

scripts/axmenuconfig.py done against the real axconfig API. Keys: Up/Down j/k, PgUp/PgDn, Enter/Right open or edit, Left/Esc back,
Space/y/n bool, ? help, s save, q quit (single key s/d/c prompt if modified). No tty or --list: read-only list, exit 0.
Run tests: put scripts/axconfig.py beside it (merge agent/L02-W03), then `cd tests/make && python3 -m unittest test_axmenuconfig`.
Open: kernel/*/Kconfig glob check once source globs land; make menuconfig integration check.
