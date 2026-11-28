# L02-W03 HANDOFF (T002 axconfig)

CLI: scripts/axconfig.py [--kconfig Kconfig] [--config .config] [--defconfig F] [-q] {defconfig FILE | oldconfig | olddefconfig | savedefconfig [OUT]}
- defconfig FILE: load FILE as user values over Kconfig defaults, write .config. Exit 1 + "axconfig: error: ..." on any error.
- oldconfig: non-interactive. Keeps every existing .config value; symbols missing from .config are filled from the defconfig (--defconfig, else configs/x86_64_defconfig next to the Kconfig, else Kconfig defaults); unknown symbols are dropped (reported).
- .config format: CONFIG_X=y / "# CONFIG_X is not set" / CONFIG_X=42 / CONFIG_X="s" (only \" and \\ escaped). Bools with unmet depends are written "is not set"; int/hex/string with unmet depends are omitted.
API: see module docstring. parse(), Config(kc), cfg.load/set/get/visible/selected/write, read_config_file().
Tests: python3 -I tests/make/test_axconfig.py
