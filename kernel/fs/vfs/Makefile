# SPDX-License-Identifier: MIT
# Host unit test for the VFS core. Host only (uses libc); the kernel build compiles *.c without test/.
CC ?= gcc
# ax/alloc.h, ax/log.h, ax/time_now.h are owned by L06 in kernel/include (not in this branch).
# REPO is a tree that has them; default is this repo. Override for a host run, e.g.
#   make REPO=/path/to/tree-with-agent-L06-files test freestanding
REPO ?= $(abspath ../../..)
AXINC = -I$(REPO)/kernel/include
export REPO
CFLAGS = -std=c11 -g -Wall -Wextra -Werror -pedantic -fsanitize=address,undefined $(AXINC) -I../include
SRC = inode.c dentry.c mount.c ops.c fd.c util.c
test: test/test_vfs.c $(SRC)
	$(CC) $(CFLAGS) test/test_vfs.c $(SRC) -o test_vfs.bin
	./test_vfs.bin; rc=$$?; rm -f test_vfs.bin; exit $$rc
freestanding:
	for f in $(SRC); do $(CC) -std=c11 -Wall -Wextra -Werror -pedantic -ffreestanding -fno-builtin $(AXINC) -I../include -c $$f -o /dev/null || exit 1; done; echo freestanding compile ok
.PHONY: test freestanding
# Needs a tree where tmpfs, fat32 and blockdev are merged (Archie's main, or a scratch merge); host only.
integration:
	sh test/run_integration.sh
.PHONY: integration
