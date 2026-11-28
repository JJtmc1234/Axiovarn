# SPDX-License-Identifier: MIT
# kernel/fs/host.mk - HOST test-harness build fragment for the filesystem code (T009). NOT a kernel build fragment: it sets CC ?=, CFLAGS ?= with -Werror -pedantic, LDFLAGS. Include it only from host Makefiles/harnesses.
# Include from a top-level Makefile or the tests/fs harness. Owner of the real contents: W01
# (kernel/fs). All tools and flags are variables so the top-level build can override them.
# Freestanding C, no libc, no kernel headers. Objects go into $(FS_BUILD), never into the source tree.

CC        ?= cc
LD        ?= ld
AR        ?= ar
FS_ROOT   ?= $(dir $(lastword $(MAKEFILE_LIST)))
FS_BUILD  ?= build/kernel/fs
# ax/alloc.h, ax/log.h, ax/time_now.h live in kernel/include, owned by other teams. REPO is a tree that has
# them (default: the repo containing this file); no copies in kernel/fs.
REPO      ?= $(abspath $(FS_ROOT)../..)
FS_CFLAGS ?= -std=c11 -Wall -Wextra -Werror -pedantic -ffreestanding -fno-builtin \
             -I$(FS_ROOT)include -I$(REPO)/kernel/include
CFLAGS    ?= $(FS_CFLAGS)
LDFLAGS   ?=

# Each fs directory appends its sources here (paths relative to FS_ROOT). vfs/ is listed below;
# tmpfs/, fat32/, ... add theirs with FS_SRCS += tmpfs/tmpfs.c ... after including this file.
FS_SRCS   ?=
FS_SRCS   += vfs/util.c vfs/inode.c vfs/dentry.c vfs/mount.c vfs/ops.c vfs/fd.c
FS_OBJS   = $(patsubst %.c,$(FS_BUILD)/%.o,$(FS_SRCS))

$(FS_BUILD)/%.o: $(FS_ROOT)%.c
	@mkdir -p $(dir $@)
	$(CC) $(FS_CFLAGS) -c $< -o $@
