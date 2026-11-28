# SPDX-License-Identifier: MIT
# userspace/Makefile.inc (owner L05-W03). Included by the top Makefile (L02), which must add:
#   -include userspace/Makefile.inc      (it currently globs only kernel/*/Makefile.inc)
# Uses BUILD, CC, J, V, ax_need from the top Makefile; defaults below let it work standalone.
BUILD ?= build
AX_MUSL_SYSROOT := $(BUILD)/userspace/musl/sysroot
AX_MUSL_LIBC    := $(AX_MUSL_SYSROOT)/lib/libc.a
AX_ROOTFS       ?= $(BUILD)/userspace/rootfs.cpio
AX_ROOTFS_SH    ?= userspace/rootfs/build.sh
# Cap parallelism at 8 even if the top Makefile's J is nproc (project rule: sane -j).
AX_USER_J       := $(shell j='$(J)'; j=$${j:-8}; [ "$$j" -gt 8 ] && j=8; echo $$j)

.PHONY: userspace rootfs musl

musl: $(AX_MUSL_LIBC)

$(AX_MUSL_LIBC): userspace/musl/build.sh
	@echo '  MUSL    $@'
	@CC='$(if $(filter default,$(origin CC)),clang,$(CC))' BUILD='$(BUILD)' J='$(AX_USER_J)' userspace/musl/build.sh

# Grows as W04-W07 land init/shell/tools/tests; each adds its prerequisite here.
# init (L05-W08): freestanding, needs no musl. Its rules live in userspace/init/Makefile.inc.
-include userspace/init/Makefile.inc
userspace: $(AX_MUSL_LIBC) $(BUILD)/userspace/init/init

# W06 owns userspace/rootfs/build.sh. Missing script fails loudly, never a fake image.
rootfs: userspace
	@test -x '$(AX_ROOTFS_SH)' || { echo 'make rootfs: not yet available: $(AX_ROOTFS_SH) (owner L05-W06)' >&2; exit 69; }
	@BUILD='$(BUILD)' OUT='$(AX_ROOTFS)' '$(AX_ROOTFS_SH)'
