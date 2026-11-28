# L06-W07 HANDOFF
tests/boot/smoke.sh: boot ISO via RUN_QEMU, grep banner in real serial log, exit 0/1/2. `-c LOG` judges an existing log. SMOKE_HARNESS=1 execs L08's axv-test. Needs real-ISO run once W03/W04 land.
