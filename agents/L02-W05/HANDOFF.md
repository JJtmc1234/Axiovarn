# L02-W05 HANDOFF

T002 genconfig. Usage: python3 scripts/genconfig.py [--config .config] [--build build] [--check] [--force]
W01 Makefile rule: $(BUILD)/config.stamp: $(CONFIG) scripts/genconfig.py -> run genconfig; include $(BUILD)/config.mk after it.
Exit 0 ok, 1 --check stale, 2 bad/missing .config. Open: W03 to confirm format ("is not set" vs =n; escapes).
