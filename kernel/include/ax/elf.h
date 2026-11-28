/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/elf.h - ELF64 parser/validator for the static ET_EXEC userspace contract.
 * Contract: docs/ELF-USERSPACE-CONTRACT.md section 1. Pure logic: no allocation, no libc,
 * no kernel state. Host-unit-tested in tests/host/exec/. Owner: L05-W13. */
#ifndef AX_ELF_H
#define AX_ELF_H
#include <stddef.h>
#include <stdint.h>

#define AX_ELF_MAX_PHDRS   128  /* program headers scanned; more is rejected (bounds the work) */
#define AX_ELF_MAX_LOAD    16
#define AX_ELF_PAGE        4096ULL
#define AX_ELF_USER_LO     0x10000ULL
/* Exclusive. Top of user space minus the 8 MiB stack reserve (ax/exec.h), so a PT_LOAD can never
 * collide with the stack: such an image is rejected here as AX_ELF_E_RANGE (ENOEXEC), not by a later map failure. */
#define AX_ELF_USER_HI     (0x00007ffffffff000ULL - (8ULL << 20))

#define AX_PF_X 1u
#define AX_PF_W 2u
#define AX_PF_R 4u

/* Return codes: 0 ok, negative = reject. Kernel maps every negative value to ENOEXEC. */
enum {
    AX_ELF_OK          = 0,
    AX_ELF_E_TRUNC     = -1,  /* image shorter than headers/segments claim */
    AX_ELF_E_MAGIC     = -2,
    AX_ELF_E_CLASS     = -3,  /* not ELF64 / little endian / EV_CURRENT */
    AX_ELF_E_MACHINE   = -4,
    AX_ELF_E_TYPE      = -5,  /* not ET_EXEC (DYN, REL, CORE...) */
    AX_ELF_E_OSABI     = -6,
    AX_ELF_E_PHDR      = -7,  /* bad phentsize/phnum/phoff */
    AX_ELF_E_DYNAMIC   = -8,  /* PT_INTERP or PT_DYNAMIC present */
    AX_ELF_E_NOLOAD    = -9,
    AX_ELF_E_SEGSIZE   = -10, /* filesz > memsz, or file range outside image, or overflow */
    AX_ELF_E_ALIGN     = -11, /* bad p_align or offset/vaddr not congruent */
    AX_ELF_E_RANGE     = -12, /* outside user range */
    AX_ELF_E_OVERLAP   = -13, /* two PT_LOAD share a page */
    AX_ELF_E_WX        = -14, /* writable and executable */
    AX_ELF_E_ENTRY     = -15, /* entry not in the file-backed part of an executable PT_LOAD */
    AX_ELF_E_STACK     = -16, /* PT_GNU_STACK missing or executable */
    AX_ELF_E_TLS       = -17, /* more than one PT_TLS, align > page, or init image not inside a PT_LOAD */
    AX_ELF_E_PHDR_VIS  = -18  /* program header table not inside a PT_LOAD */
};

struct ax_elf_seg {
    uint64_t vaddr, off, filesz, memsz;
    uint32_t flags;           /* AX_PF_* */
};

struct ax_elf_info {
    uint64_t entry;
    uint64_t phdr_vaddr;      /* AT_PHDR */
    uint16_t phent, phnum;    /* AT_PHENT, AT_PHNUM */
    uint32_t nload;
    struct ax_elf_seg load[AX_ELF_MAX_LOAD];
    int      has_tls;
    uint64_t tls_vaddr, tls_filesz, tls_memsz, tls_align;
    uint64_t brk_start;       /* page-aligned end of the highest PT_LOAD memsz */
};

/* Parse and validate img[0..len). On failure *out contents are unspecified. */
int ax_elf_parse(const void *img, size_t len, struct ax_elf_info *out);
const char *ax_elf_strerror(int err);

#endif
