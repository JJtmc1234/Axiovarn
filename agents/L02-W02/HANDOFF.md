# L02-W02 HANDOFF

Files: `Kconfig`, `configs/{x86_64,qemu,vulcanus,mother}_defconfig`.
Syntax used (W03's parser must support): source "GLOB" (glob, no match is OK), mainmenu, menu/endmenu, config, bool, int, string,
prompt-on-type-line, default [if COND], depends on COND, range LO HI, help (indented block), comments.
COND = SYM, !SYM, A && B, A || B. No `select` used yet. Root ends with `source "kernel/*/Kconfig"`; units own their defaults, so defconfigs carry no CONSOLE_* lines (unknown symbols in a defconfig should warn, per L02).
Defconfig uses .config format: CONFIG_X=y|N, `# CONFIG_X is not set`.
Validated with axconfig.py 1f46f7c before the ARCH/defconfig tweaks; re-run after 2026-11-28 tweak: defconfig exit 0 for all four. ARCH is now `default "x86_64" if ARCH_X86_64`. DEBUG is on only in x86_64 and qemu defconfigs (dev phase); vulcanus and mother are DEBUG off. TELEMETRY_LEVEL=0 everywhere. Not run: real L03 kernel/console/Kconfig, make targets.
