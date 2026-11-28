# L02-W02 HANDOFF

Files: `Kconfig`, `configs/{x86_64,qemu,vulcanus,mother}_defconfig`.
Syntax used (W03's parser must support): mainmenu, menu/endmenu, config, bool, int, string,
prompt-on-type-line, default [if COND], depends on COND, range LO HI, help (indented block), comments.
COND = SYM, !SYM, A && B, A || B. No `select` used yet, no `source` yet (single root file).
Defconfig uses .config format: CONFIG_X=y|N, `# CONFIG_X is not set`.
Not yet validated by a real parser; no verification claimed.
