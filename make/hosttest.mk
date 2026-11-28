# SPDX-License-Identifier: MIT
# make/hosttest.mk: shared "never dump core" object for host tests. Owner: L02-W03.
# Optional include (like the other fragments): `-include make/hosttest.mk` from make/targets.mk.
#
#   AX_NODUMP_OBJ      $(BUILD)/hosttest/ax_nodump.o, built with the caller's CC and nothing else
#                      (no CFLAGS, so no sanitizer instrumentation on the constructor).
#                      Add it to EVERY host test link line; also depend on it:
#                        mytest: mytest.c $(AX_NODUMP_OBJ)
#                        	$(CC) $(CFLAGS) -o $@ mytest.c $(AX_NODUMP_OBJ) $(AX_NODUMP_LDFLAGS)
#   AX_NODUMP_LDFLAGS  -Wl,-u,ax_nodump_linked. Only needed when the object comes out of a static
#                      archive (libfoo.a): it forces the linker to extract it. It does NOT fail when
#                      the object is missing; that is the caller's job (list it on the link line).
# Variables use ?= so the top Makefile's values win. The rule has no phony target and writes only
# under $(BUILD)/hosttest.
BUILD            ?= build
AX_NODUMP_SRC    ?= tests/common/ax_nodump.c
AX_NODUMP_OBJ    ?= $(BUILD)/hosttest/ax_nodump.o
AX_NODUMP_LDFLAGS ?= -Wl,-u,ax_nodump_linked

$(AX_NODUMP_OBJ): $(AX_NODUMP_SRC)
	$(if $(Q),$(Q),@)mkdir -p '$(@D)'
	$(Q)$(CC) -O2 -Wall -Wextra -c -o '$@' '$<'
