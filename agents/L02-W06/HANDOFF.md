# L02-W06 HANDOFF

File: make/targets.mk (include from top Makefile; all vars use ?=).
- iso -> scripts/mkiso.sh (owner L06); run -> scripts/run-qemu.sh --iso $(ISO); debug -> same + --debug (owner L06); test -> tests/boot/axv-test (owner L08).
- Env to delegates: ISO KERNEL BUILD AXV_ISO AXV_BUILD AXV_CONFIG.
- Missing/non-executable delegate: stderr "make <t>: not yet available: <path> does not exist|is not executable (owner Lxx)", delegate status 69, make exits 2.
- Delegate non-zero: stderr "make <t>: <script> exited with status N"; make exits 2 (GNU make cannot pass N through). run-qemu.sh returns 33 for a guest pass, so `make run` reports failure on 33.
- modules: STUB, prints that nothing was built, exit 0.
- clean: rm -rf $(BUILD). distclean: clean + rm -f $(CONFIG).
- Not done: real-script and real-Makefile integration; iso has no kernel prerequisite (W01 can add one).
