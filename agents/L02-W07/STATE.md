# L02-W07 STATE

- Task: T002 tests/make/ + `make check-make` (assigned by L02)
- Status: tests written; self-checked against a throwaway reference Makefile (NOT the real one, which does not exist yet). Against the real tree they fail with "Makefile missing" until L02-W01 lands.
- Files I own: tests/make/{lib.sh,run.sh,check-make.mk,test_*.sh}
- Open: exact-exit-code passthrough impossible in GNU make (always 2); tests check non-zero + delegate code visible in output. Needs L02 decision. Also contract says "clean removes build/": tests assume $(BUILD).
- Comms: lead L02 and siblings only.
