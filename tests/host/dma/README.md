<!-- SPDX-License-Identifier: MIT -->
# tests/host/dma: host test infrastructure for T023 (DMA allocator)
Owner: L11-W07. Evidence label for everything here: HOST-TESTED (no QEMU).

- The real `ax/pmm.h`, `ax/paging.h`, `ax/memmap.h`, `ax/boot.h` from `kernel/include` are used (L04's mm is on main); the former stub-include copies were removed. `fake_phys.c` provides the implementations.
- `fake_phys.c/.h`: implements ax_page_alloc/ax_page_free/ax_pmm_bad_frees/ax_pmm_get_stats,
  ax_phys_to_virt/ax_hhdm_virt_to_phys (out of line, as on combo), ax_boot_info (hhdm_offset points at a heap arena),
  ax_aspace_kernel and ax_translate (arena plus registered extra mappings).
  Control and observation API is in `fake_phys.h` (reset arena/base, fault injection, dirty pages, counters).
- Deliberate model choices (not claims about L04's code): non-DMA32 allocs search from the top of
  the arena, DMA32/LOW1M from the bottom; unzeroed blocks are poisoned with 0xA5; frame 0 reserved;
  blocks naturally aligned on the physical address; bad frees rejected and counted.
- Not modelled: zones as separate free lists, SMP, interrupts, real page tables.
- `test_fake_phys.c` + `run-host.sh`: self-test of the fake (`sh tests/host/dma/run-host.sh`).

Use from your own test:
    cc -std=gnu11 -DAX_HOST_TEST -Ikernel/include -Itests/host/dma \
       kernel/mm/dma.c tests/host/dma/fake_phys.c your_test.c
