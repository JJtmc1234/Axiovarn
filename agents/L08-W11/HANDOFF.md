# L08-W11 HANDOFF
firmware.sh done and smoke-tested with real QEMU/OVMF. shellcheck is not installed on Mother, so W15 should lint it.
Interface: `firmware.sh [--code|--vars|--env|--list]`, needs AXV_RUN_DIR; overrides AXV_OVMF_CODE+AXV_OVMF_VARS.
