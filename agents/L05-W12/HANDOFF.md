# L05-W12 HANDOFF

Run: tests/qemu/usermode.sh (exit 33 = pass), --negative (exit 35 = control triggered), --negative-fork (exit 35).
Builds into build/ut*/, OVMF temp in ~/.cache/axiovarn/L05-W12. Enabled by -DAX_USERMODE_SELFTEST and --wrap=kmain.
Needs W10 ax/syscall.h, ax/syscall_dispatch.h and ax/abi_types.h (rev 3, frame 128 bytes) in the tree.
Interfaces: ax/usermode.h, ax/fixup.h (for L04's #PF handler, unchanged), ax/arch_user.h (W10's ops).
