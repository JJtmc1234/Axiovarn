# SPDX-License-Identifier: MIT
# Named GNUmakefile (not Makefile): W09's infra branch has its own tests/host/mm/Makefile for its self-test.
# mm host tests (T005). Plain gcc, no QEMU: "host-tested, not QEMU-verified".
# One binary per suite, because heap.c and pmm.c both define ax_page_alloc.
CC ?= gcc
CFLAGS ?= -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined
KSRC ?= ../../../kernel
INFRA_DIR ?= .
OUT ?= .
INFRA_SRC := $(wildcard $(INFRA_DIR)/fake_phys.c $(INFRA_DIR)/fake_memmap.c $(INFRA_DIR)/fake_ptalloc.c)
INC := -I$(KSRC)/include -I$(INFRA_DIR) -idirafter ../stubs
BIN := $(OUT)/mm-heap-tests $(OUT)/mm-pmm-tests $(OUT)/mm-walk-tests $(OUT)/mm-map-tests $(OUT)/mm-umap-tests
.PHONY: test clean
test: $(BIN)
	@rc=0; for b in $(BIN); do $$b || rc=1; done; exit $$rc

HEAP_HAVE := $(wildcard $(KSRC)/mm/heap.c)
PMM_HAVE  := $(wildcard $(KSRC)/mm/pmm.c)
WALK_HAVE := $(wildcard $(KSRC)/mm/walk.c $(KSRC)/mm/pte.c)

$(OUT)/mm-heap-tests: main.c test_mm_heap.c $(HEAP_HAVE)
	$(CC) $(CFLAGS) -DRUN_HEAP $(if $(HEAP_HAVE),-DHAVE_HEAP -DAX_HOST_TEST) $(INC) -o $@ main.c test_mm_heap.c $(HEAP_HAVE)
$(OUT)/mm-pmm-tests: main.c test_mm_pmm.c $(PMM_HAVE) $(INFRA_SRC)
	$(CC) $(CFLAGS) -DRUN_PMM $(if $(and $(PMM_HAVE),$(INFRA_SRC)),-DHAVE_PMM) $(INC) -o $@ main.c test_mm_pmm.c $(PMM_HAVE) $(INFRA_SRC)
$(OUT)/mm-walk-tests: main.c test_mm_walk.c $(WALK_HAVE) $(INFRA_SRC)
	$(CC) $(CFLAGS) -DRUN_WALK $(if $(and $(WALK_HAVE),$(INFRA_SRC)),-DHAVE_WALK) $(INC) -o $@ main.c test_mm_walk.c $(WALK_HAVE) $(INFRA_SRC)
MAP_HAVE := $(wildcard $(KSRC)/mm/map.c)
$(OUT)/mm-map-tests: main.c test_mm_map.c $(MAP_HAVE) $(PMM_HAVE) $(WALK_HAVE) $(INFRA_SRC)
	$(CC) $(CFLAGS) -DRUN_MAP $(if $(and $(MAP_HAVE),$(PMM_HAVE),$(WALK_HAVE),$(INFRA_SRC)),-DHAVE_MAP) $(INC) -o $@ main.c test_mm_map.c $(MAP_HAVE) $(PMM_HAVE) $(WALK_HAVE) $(INFRA_SRC)
$(OUT)/mm-umap-tests: test_mm_umap.c $(MAP_HAVE) $(PMM_HAVE) $(WALK_HAVE) $(INFRA_SRC)
	$(CC) $(CFLAGS) $(INC) -o $@ test_mm_umap.c $(MAP_HAVE) $(PMM_HAVE) $(WALK_HAVE) $(INFRA_SRC)
clean:
	rm -f $(BIN) $(OUT)/*.o
