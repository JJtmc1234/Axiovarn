# L06-W01 HANDOFF
Build: `scripts/build-kernel.sh [VAR=value]` -> build/kernel.elf (rules in kernel/Makefile.inc, also includable from the top Makefile; target `kernel`).
Needs at least one kernel/**/*.c, else it exits with an error. Next: re-run once W02/W05/W06 sources land and verify entry, segments and Limine boot.
