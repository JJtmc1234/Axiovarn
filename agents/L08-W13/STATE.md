# L08-W13 STATE

- Project: Axiovarn. Branch agent/L08-W13.
- Task (from L08, T004 plan): failure diagnostics via QMP.
- Files owned: tests/boot/diag.py, tests/boot/test_diag.py
- Status: diag.py done; now reads QMP socket from D/qmp.path (long-path fix), post-mortem triple-fault from qemu.log. 5/5 tests pass.
