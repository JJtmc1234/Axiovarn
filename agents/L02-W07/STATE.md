# L02-W07 STATE
- Task: T002 tests/make/ + `make check-make` (assigned by L02)
- Status: suite complete; run against W01 c74de8c Makefile + W06 ab63b1e targets.mk (scratch copy, not merged).
- Last real result (W01 c71c945 + W06 ab63b1e, scratch copy): 8 files, 297 checks, 297 pass. New test_clean_guard.sh (88 checks, all make -n except one real clean of a sandbox dir); it fails 64 checks on the older c74de8c Makefile, so it discriminates.
- Files I own: tests/make/{lib.sh,run.sh,check-make.mk,test_*.sh}
- Untested: real mkiso/run-qemu/axv-test, QEMU, defconfig/menuconfig targets (sandbox uses stubs for genconfig.py, version.sh, kernel rule).
