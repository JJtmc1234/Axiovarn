/* SPDX-License-Identifier: GPL-3.0-only */
/* ELF64 static ET_EXEC parser/validator. See docs/ELF-USERSPACE-CONTRACT.md section 1. Owner: L05-W13.
 * Freestanding: no libc, no allocation. All arithmetic on untrusted fields is overflow checked. */
#include "ax/elf.h"

#define EI_NIDENT 16
#define PT_NULL 0u
#define PT_LOAD 1u
#define PT_DYNAMIC 2u
#define PT_INTERP 3u
#define PT_TLS 7u
#define PT_GNU_STACK 0x6474e551u
#define ET_EXEC 2
#define EM_X86_64 62

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)rd16(p) | ((uint32_t)rd16(p + 2) << 16); }
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }

/* a + b without wrapping; returns 1 on overflow. */
static int add_ovf(uint64_t a, uint64_t b, uint64_t *r) { *r = a + b; return *r < a; }

int ax_elf_parse(const void *img, size_t len, struct ax_elf_info *out)
{
    const uint8_t *p = img;
    if (len < 64) return AX_ELF_E_TRUNC;
    if (p[0] != 0x7f || p[1] != 'E' || p[2] != 'L' || p[3] != 'F') return AX_ELF_E_MAGIC;
    if (p[4] != 2 || p[5] != 1 || p[6] != 1) return AX_ELF_E_CLASS;
    if (p[7] != 0 && p[7] != 3) return AX_ELF_E_OSABI;          /* SYSV or GNU */
    if (rd16(p + 16) != ET_EXEC) return AX_ELF_E_TYPE;
    if (rd16(p + 18) != EM_X86_64) return AX_ELF_E_MACHINE;
    if (rd32(p + 20) != 1) return AX_ELF_E_CLASS;

    uint64_t entry = rd64(p + 24), phoff = rd64(p + 32);
    uint16_t phentsize = rd16(p + 54), phnum = rd16(p + 56);
    if (phentsize != 56 || phnum == 0 || phnum > AX_ELF_MAX_PHDRS) return AX_ELF_E_PHDR;
    uint64_t phend;
    if (add_ovf(phoff, (uint64_t)phnum * phentsize, &phend)) return AX_ELF_E_PHDR;
    if (phend > len) return AX_ELF_E_TRUNC;

    out->entry = entry;
    out->phent = phentsize;
    out->phnum = phnum;
    out->nload = 0;
    out->has_tls = 0;
    out->tls_vaddr = out->tls_filesz = out->tls_memsz = out->tls_align = 0;
    out->phdr_vaddr = 0;
    out->brk_start = 0;
    int have_stack = 0, stack_x = 0;

    for (unsigned i = 0; i < phnum; i++) {
        const uint8_t *h = p + phoff + (uint64_t)i * 56;
        uint32_t type = rd32(h), flags = rd32(h + 4);
        uint64_t off = rd64(h + 8), va = rd64(h + 16), filesz = rd64(h + 32), memsz = rd64(h + 40),
                 align = rd64(h + 48);
        if (type == PT_INTERP || type == PT_DYNAMIC) return AX_ELF_E_DYNAMIC;
        if (type == PT_GNU_STACK) {
            have_stack = 1;
            if (flags & AX_PF_X) stack_x = 1;
        } else if (type == PT_TLS) {
            if (out->has_tls) return AX_ELF_E_TLS;
            if (align > AX_ELF_PAGE) return AX_ELF_E_TLS;
            if (filesz > memsz) return AX_ELF_E_SEGSIZE;
            out->has_tls = 1;
            out->tls_vaddr = va; out->tls_filesz = filesz; out->tls_memsz = memsz; out->tls_align = align;
        } else if (type == PT_LOAD) {
            uint64_t fend, mend;
            if (out->nload >= AX_ELF_MAX_LOAD) return AX_ELF_E_PHDR;
            if (filesz > memsz) return AX_ELF_E_SEGSIZE;
            if (add_ovf(off, filesz, &fend) || fend > len) return AX_ELF_E_SEGSIZE;
            if (add_ovf(va, memsz, &mend)) return AX_ELF_E_SEGSIZE;
            if (align == 0 || (align & (align - 1))) return AX_ELF_E_ALIGN;
            if (align > 1 && align < AX_ELF_PAGE) return AX_ELF_E_ALIGN;
            if (align > 1 && (off % align) != (va % align)) return AX_ELF_E_ALIGN;
            if ((off % AX_ELF_PAGE) != (va % AX_ELF_PAGE)) return AX_ELF_E_ALIGN;
            if (va < AX_ELF_USER_LO || mend > AX_ELF_USER_HI) return AX_ELF_E_RANGE;
            if ((flags & AX_PF_W) && (flags & AX_PF_X)) return AX_ELF_E_WX;
            /* A zero-size segment maps nothing; keep the table clean by skipping it. */
            if (memsz == 0) continue;
            uint64_t lo = va / AX_ELF_PAGE, hi = (mend + AX_ELF_PAGE - 1) / AX_ELF_PAGE;
            for (uint32_t j = 0; j < out->nload; j++) {
                const struct ax_elf_seg *o = &out->load[j];
                uint64_t olo = o->vaddr / AX_ELF_PAGE,
                         ohi = (o->vaddr + o->memsz + AX_ELF_PAGE - 1) / AX_ELF_PAGE;
                if (lo < ohi && olo < hi) return AX_ELF_E_OVERLAP;
            }
            struct ax_elf_seg *s = &out->load[out->nload++];
            s->vaddr = va; s->off = off; s->filesz = filesz; s->memsz = memsz; s->flags = flags;
            uint64_t brk = hi * AX_ELF_PAGE;
            if (brk > out->brk_start) out->brk_start = brk;
        }
    }
    if (out->nload == 0) return AX_ELF_E_NOLOAD;
    if (!have_stack || stack_x) return AX_ELF_E_STACK;

    int entry_ok = 0, phdr_ok = 0;
    for (uint32_t j = 0; j < out->nload; j++) {
        const struct ax_elf_seg *s = &out->load[j];
        /* entry must be file-backed code: not in the zero-filled tail of the segment */
        if ((s->flags & AX_PF_X) && entry >= s->vaddr && entry - s->vaddr < s->filesz) entry_ok = 1;
        if (!phdr_ok && s->off <= phoff && phend <= s->off + s->filesz) {
            out->phdr_vaddr = s->vaddr + (phoff - s->off);
            phdr_ok = 1;
        }
    }
    if (!entry_ok) return AX_ELF_E_ENTRY;
    if (out->has_tls && out->tls_filesz) {          /* TLS init image must be file-backed inside one PT_LOAD */
        int tls_ok = 0;
        for (uint32_t j = 0; j < out->nload; j++) {
            const struct ax_elf_seg *s = &out->load[j];
            uint64_t tend;
            if (add_ovf(out->tls_vaddr, out->tls_filesz, &tend)) break;
            if (out->tls_vaddr >= s->vaddr && tend <= s->vaddr + s->filesz) tls_ok = 1;
        }
        if (!tls_ok) return AX_ELF_E_TLS;
    }
    if (!phdr_ok) return AX_ELF_E_PHDR_VIS;
    return AX_ELF_OK;
}

const char *ax_elf_strerror(int e)
{
    switch (e) {
    case AX_ELF_OK: return "ok";
    case AX_ELF_E_TRUNC: return "truncated image";
    case AX_ELF_E_MAGIC: return "bad ELF magic";
    case AX_ELF_E_CLASS: return "not ELF64 little endian v1";
    case AX_ELF_E_MACHINE: return "not x86-64";
    case AX_ELF_E_TYPE: return "not ET_EXEC";
    case AX_ELF_E_OSABI: return "unsupported OS/ABI";
    case AX_ELF_E_PHDR: return "bad program header table";
    case AX_ELF_E_DYNAMIC: return "PT_INTERP/PT_DYNAMIC (dynamic linking unsupported)";
    case AX_ELF_E_NOLOAD: return "no PT_LOAD";
    case AX_ELF_E_SEGSIZE: return "bad segment size";
    case AX_ELF_E_ALIGN: return "bad segment alignment";
    case AX_ELF_E_RANGE: return "segment outside user range";
    case AX_ELF_E_OVERLAP: return "segments share a page";
    case AX_ELF_E_WX: return "writable+executable segment";
    case AX_ELF_E_ENTRY: return "entry not in executable segment";
    case AX_ELF_E_STACK: return "PT_GNU_STACK missing or executable";
    case AX_ELF_E_TLS: return "bad PT_TLS";
    case AX_ELF_E_PHDR_VIS: return "program headers not covered by a PT_LOAD";
    default: return "unknown error";
    }
}
