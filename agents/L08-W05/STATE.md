# L08-W05 STATE
- Task: T004 part, tests/boot/axv-test (entry, aggregate, text+JSON report, exit code).
- Status: implemented and committed on agent/L08-W05; verified with real W02/W03/W04 modules and a fake runner. Not yet verified with real QEMU fixtures (waiting on run.sh --firmware bios and supervise --watch/--until-count).
- Exit codes: 0 pass, 1 fail/crash, 2 timeout, 3 harness error.
