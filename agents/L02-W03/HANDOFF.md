# L02-W03 HANDOFF (T002 axconfig)

CLI: scripts/axconfig.py [--kconfig Kconfig] [--config .config] [--defconfig F] [-q] {defconfig FILE | oldconfig | olddefconfig | savedefconfig [OUT]}
- defconfig FILE: load FILE as user values over Kconfig defaults, write .config. Exit 1 + "axconfig: error: ..." on any error.
- Source globs: `source "kernel/*/Kconfig"` expands sorted relative to the root Kconfig dir; no match OK; missing non-glob file = error. Unknown symbols in defconfig/.config print a stderr warning (even with -q) and are dropped.
- oldconfig: non-interactive. Keeps every existing .config value; symbols missing from .config are filled from the defconfig (--defconfig, else configs/x86_64_defconfig next to the Kconfig, else Kconfig defaults); unknown symbols are dropped (reported).
- .config format: CONFIG_X=y / "# CONFIG_X is not set" / CONFIG_X=42 / CONFIG_X="s" (only \" and \\ escaped). Bools with unmet depends are written "is not set"; int/hex/string with unmet depends are omitted.
API: see module docstring. parse(), Config(kc), cfg.load/set/get/visible/selected/write, read_config_file().
Tests: python3 -I tests/make/test_axconfig.py
Hardening (review W12): bad/out-of-range/duplicate .config values warn on stderr (key, reason, value used) and are dropped; set() rejects out-of-range instead of clamping; symbol names must be [A-Za-z0-9_]+; default literals are type-checked at the default line; `source` with `..`/absolute path rejected; dependency/select cycles and select-over-unmet-depends warn; non-UTF-8/unwritable/directory paths give "axconfig: error:" rc 1, no stale .tmp; UTF-8 BOM accepted.
UI API for W04: cfg.entries(show_all=False) -> [Entry(kind,depth,name,type,prompt,title,help,value,raw,visible,editable,selected,sym)], cfg.set/unset/modified/write/warnings/select_warnings.
Known: hex ints are emitted verbatim (e.g. 0x10); strings with # or $( are written verbatim, W05 must escape for config.mk. Duplicate `config X` blocks merge (Linux behaviour).
