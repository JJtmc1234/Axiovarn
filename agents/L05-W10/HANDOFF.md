# L05-W10 HANDOFF
Run: tests/host/syscall/run.sh
Next: wire ax_syscall_ops_t to real backends (W11 proc, L04 mm, L07 vfs, W12 entry stub + fixup copy). Then QEMU suite with L08 harness.
Open: argv/envp copy-in is left to the ELF loader (W13); unknown_syscall hook needs ax/log.h.
