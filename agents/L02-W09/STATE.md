# L02-W09 STATE

Branch agent/L02-W09. Task: T002 sub-task, scripts/check-tools.sh and `make doctor` target text.

## Status
REVIEW. scripts/check-tools.sh written and run on Mother.
Run results: all present gives rc 0, forced missing clang/OVMF/limine files gives rc 1 listing exactly those, bad flag rc 2.
Not run: inside a real Makefile (no top Makefile on my branch yet). Target text sent to W01 and L02.

## Notes
Required: clang, ld.lld, make, xorriso, qemu-system-x86_64, python3, limine, OVMF CODE, limine data files.
Optional notes: git, qemu-img, /dev/kvm.
Read only. Overrides by env: CC LD MAKE XORRISO QEMU PYTHON3 LIMINE OVMF_CODE LIMINE_DIR.

## Update
Added make >= 4.3 check (grouped targets). Required, names found version, non GNU make also fails.
Run with fake make scripts: 4.2.1 rc1, 3.81 rc1, "BSD make" rc1, 4.3 rc0, 5.0 rc0, real 4.4.1 rc0.
No committed mutation test yet, will add if W14 asks.
