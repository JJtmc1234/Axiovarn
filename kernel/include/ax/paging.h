/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/paging.h - x86-64 address spaces and page mappings.
 * DRAFT (T005 not yet confirmed by Archie). Proposal by L04-W06 for L04/L05/L06.
 * No implementation exists. Names and signatures may change.
 *
 * Model: 4-level paging (5-level later). The top half (PML4 slots 256..511) is
 * the kernel half and is identical in every address space: the kernel PML4
 * slots are pre-populated at boot, so a later kernel mapping is visible in all
 * address spaces without per-space updates. The bottom half is per space.
 * Frames passed to ax_map() are NOT owned by the mapping; ax_map_alloc() maps
 * frames the mapping owns. Errors are negative errno.
 */
#ifndef AX_PAGING_H
#define AX_PAGING_H

#include <stddef.h>
#include <stdint.h>
#include <ax/boot.h>  /* ax_boot_info()->hhdm_offset */
#include <ax/pmm.h>   /* AX_PAGE_SIZE, page allocator */

struct ax_aspace;  /* opaque */
struct ax_regs;    /* ax/cpu.h */

/* Mapping flags. Readable is implied. Not executable unless AX_MAP_EXEC (NX). */
#define AX_MAP_WRITE      (1u << 0)
#define AX_MAP_USER       (1u << 1)  /* accessible from ring 3 */
#define AX_MAP_EXEC       (1u << 2)
#define AX_MAP_UNCACHED   (1u << 3)  /* strong uncached: device MMIO, xAPIC/IOAPIC */
#define AX_MAP_WC         (1u << 4)  /* write combining: framebuffer */
#define AX_MAP_GLOBAL     (1u << 5)  /* kernel mappings only */
#define AX_MAP_HUGE       (1u << 6)  /* hint: 2 MiB / 1 GiB pages if aligned */
/* W^X is enforced (decided by L04): ax_map/ax_map_alloc/ax_protect return
 * -EINVAL for WRITE|EXEC together. */

/* ---- direct map (HHDM) ----
 * Physical memory that the bootloader mapped (usable, bootloader-reclaimable,
 * kernel, framebuffer; NOT MMIO or, under base revision 3, ACPI tables) is
 * reachable at hhdm_offset + phys. For MMIO use ax_mmio_map (ax/mmio.h). */
/* ax_phys_to_virt / ax_hhdm_virt_to_phys are declared in ax/pmm.h (W04) and defined in pmm.c:
 * one owner, so they are not repeated here. */
#include <ax/pmm.h>

/* ---- address spaces ---- */
/* Adopt the page tables Limine left active as the kernel space, pre-populate
 * every kernel PML4 slot, keep it as the template. BSP only, after ax_pmm_init. */
int ax_paging_init(uint64_t hhdm_offset);

struct ax_aspace *ax_aspace_kernel(void);              /* never freed */
struct ax_aspace *ax_aspace_new(void);                 /* kernel half shared; NULL on ENOMEM */
void              ax_aspace_destroy(struct ax_aspace *as); /* frees owned frames and tables.
   Panics if `as` is the active space of the CALLING CPU. CALLER GUARANTEE for every other CPU: `as` is
   not loaded in any CPU's CR3 (L05 stage 1: a CPU switches to the kernel space whenever it runs a thread
   without a user space, so the reaper/parent destroys only after the exiting thread's CPU has switched
   away). No per-space active_cpus/refcount exists yet; it arrives with lazy CR3 + TLB shootdown. */
/* Duplicate `parent` for fork. v1 deep-copies every user frame; copy-on-write
 * will arrive behind this same call. Kernel half shared. NULL on ENOMEM.
 * Refcounting of address spaces is owned by the caller (L05 scheduler/process
 * code): this layer keeps no reference count, ax_aspace_destroy frees outright.
 * Frames whose leaf PTE has AX_PTE_OWNED (software bit 9) are copied (4 KiB and
 * 2 MiB leaves); non-owned frames are shared by reference. Owned 1 GiB leaves are
 * unsupported: clone returns NULL. Implementation: kernel/mm/aspace.c (W02). */
struct ax_aspace *ax_aspace_clone(struct ax_aspace *parent);

/* The active (CR3) space is per CPU. Never NULL after ax_paging_init (a CPU that never switched reports the kernel space). */
struct ax_aspace *ax_aspace_current(void);             /* of the calling CPU */
struct ax_aspace *ax_aspace_active(void);              /* same as ax_aspace_current() */
/* Load `as` (NULL = the kernel space) into this CPU's CR3 unless it is already active here (PCID later).
 * Precondition: IF=0 or preemption off (it is called from schedule()). It allocates nothing, prints nothing, takes
 * no lock, never sleeps or panics, touches no user memory, and reads only as->root_phys. The per-CPU slot is
 * written only here, by its own CPU, BEFORE the CR3 write (a remote PTE change in between can then only cause a spurious IPI); other CPUs may read it with a relaxed atomic load.
 * ax_aspace_switch() is the older name, same behaviour. */
void              ax_aspace_switch_cpu(struct ax_aspace *as);
void              ax_aspace_switch(struct ax_aspace *as);
uint64_t          ax_aspace_root_phys(const struct ax_aspace *as);  /* CR3 value */

/* ---- mappings (addresses and lengths page aligned; return 0 or -errno) ---- */
int ax_map(struct ax_aspace *as, uint64_t virt, uint64_t phys, size_t len, uint32_t flags);

/* Allocate zeroed frames and map them; the mapping owns the frames. Honours
 * USER|WRITE without EXEC (W^X still enforced). USER mappings below
 * AX_USER_MIN (0x10000) or reaching AX_USER_MAX (exclusive) are rejected with -EINVAL, as are
 * non-USER mappings in the user half and USER mappings in the kernel half. */
int ax_map_alloc(struct ax_aspace *as, uint64_t virt, size_t len, uint32_t flags);

/* Remove a range. Owned frames are freed, others left alone. Unmapped pages
 * are ignored. Local TLB flushed; SMP TLB shootdown is a TODO (deferred). */
int ax_unmap(struct ax_aspace *as, uint64_t virt, size_t len);

/* Change flags on an existing range; -ENOENT if any page is unmapped. */
int ax_protect(struct ax_aspace *as, uint64_t virt, size_t len, uint32_t flags);

/* Range-checked variants for user-facing code (munmap/mprotect, uvm). The whole range must lie in
 * [AX_USER_RANGE_MIN, AX_USER_RANGE_MAX) (<ax/user_range.h>), page aligned, len > 0, else -EINVAL
 * and nothing is touched. ax_protect_user requires AX_MAP_USER in flags and is all-or-nothing
 * (-ENOENT if any page is unmapped, -EINVAL on a huge leaf or W+X, before any PTE changes). */
int ax_unmap_user(struct ax_aspace *as, uint64_t virt, size_t len);
int ax_protect_user(struct ax_aspace *as, uint64_t virt, size_t len, uint32_t flags);

/* Translate. Returns 0 and fills *phys (and *flags if non-NULL), else -ENOENT. */
int ax_translate(struct ax_aspace *as, uint64_t virt, uint64_t *phys, uint32_t *flags);

/* Kernel MMIO mapping (xAPIC, IOAPIC, HPET) is in ax/mmio.h, usable earlier
 * than ax_paging_init. */

/* ---- cross-space copies (ELF loading, exec arguments) ----
 * Write through the HHDM into the frames of `as`, so they work on read-only and
 * NX pages and on spaces that are not current. They allocate nothing and map
 * nothing: the caller maps the range first (ax_map_alloc). Return -EFAULT if
 * any page in the range is unmapped (partial progress is not rolled back). */
int ax_aspace_copy_to(struct ax_aspace *as, uint64_t dst_virt, const void *src, size_t len);
int ax_aspace_copy_from(struct ax_aspace *as, void *dst, uint64_t src_virt, size_t len);
int ax_aspace_zero(struct ax_aspace *as, uint64_t dst_virt, size_t len);  /* ELF .bss */

/* ---- page faults ----
 * Register one handler for #PF (vector 14) from user or kernel code: COW and
 * demand paging. addr is CR2, err the hardware error code, regs the frame
 * (ax/cpu.h). Return 0 if the fault was resolved and the instruction may
 * retry, non-zero to fall through to the default (kill the task / panic).
 * Implemented by hooking W03's exception.c via ax_exception_set_hook(14, ...)
 * (coordinate with W03). One handler only; -EBUSY if already registered. */
typedef int (*ax_pf_handler_fn)(uint64_t addr, uint32_t err, struct ax_regs *regs);
int ax_pf_register_handler(ax_pf_handler_fn h);

/* ---- kernel stacks ----
 * `pages` usable pages of kernel stack in the kernel half with an unmapped
 * guard page below the lowest one, so overflow faults instead of corrupting
 * memory. Returns the lowest usable address (the stack grows down from
 * result + pages * AX_PAGE_SIZE), NULL on failure. Frames are owned by the
 * stack and freed by ax_kstack_free. */
void *ax_kstack_alloc(size_t pages);
void  ax_kstack_free(void *stack, size_t pages);

/* ---- TLB ---- */
void ax_tlb_flush_page(uint64_t virt);  /* local CPU, invlpg */
void ax_tlb_flush_all(void);            /* local CPU */

/* Layout constants (confirmed by L05 review). */
#define AX_USER_MIN     0x0000000000010000ull   /* lowest allowed USER mapping */
/* AX_USER_MAX is EXCLUSIVE (L04 ruling): the first address user code may not
 * touch; the page at AX_USER_MAX stays unmapped as a guard. Valid user
 * mappings are [AX_USER_MIN, AX_USER_MAX). ax_map checks length overflow.
 * L05's loader uses it as the exclusive stack top. */
#define AX_USER_MAX     0x00007FFFFFFFF000ull
#define AX_KERNEL_BASE  0xFFFF800000000000ull   /* start of the kernel half */

/* ---- Kernel virtual address layout (T005, agreed with L04, W08) ----
 *
 *   0x0000000000010000 .. AX_USER_MAX    user, per address space (see below)
 *   0xFFFF800000000000 ..                kernel half starts (AX_KERNEL_BASE)
 *     hhdm_offset .. +max physical       HHDM: Limine chooses hhdm_offset (rev 3+
 *                                        default 0xFFFF800000000000); covers
 *                                        only usable, bootloader-reclaimable,
 *                                        kernel and framebuffer memory (rev 3),
 *                                        NOT MMIO or ACPI tables
 *   0xFFFFC80000000000 + 64 GiB          MMIO and ACPI-table region (ax/mmio.h)
 *   0xFFFFC90000000000 + 64 GiB          kernel stack arena (W08, kstack.c)
 *   0xFFFFFFFF80000000 .. top            kernel image and modules (2 GiB)
 *
 * No two regions overlap (checked by the _Static_asserts below, and at boot by
 * ax_mm_early_init for the HHDM, whose size depends on the machine). The
 * kernel half is shared by every address space. */
#define AX_MMIO_BASE     0xFFFFC80000000000ull
#define AX_MMIO_SIZE     (64ull << 30)
#define AX_KSTACK_BASE   0xFFFFC90000000000ull
#define AX_KSTACK_SIZE   (64ull << 30)
#define AX_KIMAGE_BASE   0xFFFFFFFF80000000ull

_Static_assert(AX_MMIO_BASE >= AX_KERNEL_BASE, "mmio region below kernel half");
_Static_assert(AX_MMIO_BASE + AX_MMIO_SIZE <= AX_KSTACK_BASE, "mmio overlaps kstack arena");
_Static_assert(AX_KSTACK_BASE + AX_KSTACK_SIZE <= AX_KIMAGE_BASE, "kstack arena overlaps kernel image");
_Static_assert(AX_USER_MAX < AX_KERNEL_BASE, "user range reaches kernel half");

#endif /* AX_PAGING_H */
