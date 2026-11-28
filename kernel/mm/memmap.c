/* SPDX-License-Identifier: GPL-3.0-only */
/* Memory map normalization and PMM statistics (T005, L04-W11). See ax/memmap.h.
 * The pure functions have no dependencies and are built on the host by
 * tests/host/mm/test_memmap.c; ax_memmap_boot/ax_pmm_dump need the kernel. */
#include <ax/memmap.h>

#define PAGE_SZ 4096ull  /* private: ax/pmm.h owns the public page-size macro */

static uint64_t align_up(uint64_t v)   { return (v + PAGE_SZ - 1) & ~(PAGE_SZ - 1); }
static uint64_t align_down(uint64_t v) { return v & ~(PAGE_SZ - 1); }

/* Insertion sort by base: n is small (tens of entries). */
static void sort_ranges(struct ax_region *r, size_t n)
{
    for (size_t i = 1; i < n; i++) {
        struct ax_region t = r[i];
        size_t j = i;
        while (j > 0 && r[j - 1].base > t.base) { r[j] = r[j - 1]; j--; }
        r[j] = t;
    }
}

static int zone_of(uint64_t addr)
{
    return addr < AX_LOW1M_END ? AX_ZONE_LOW1M :
           addr < AX_DMA32_END ? AX_ZONE_DMA32 : AX_ZONE_NORMAL;
}

static uint64_t zone_end(int z)
{
    return z == AX_ZONE_LOW1M ? AX_LOW1M_END :
           z == AX_ZONE_DMA32 ? AX_DMA32_END : UINT64_MAX;
}

/* Append [b, e), splitting at zone boundaries. Returns new count or -1. */
static size_t emit(struct ax_region *out, size_t cnt, size_t max, uint64_t b, uint64_t e)
{
    while (b < e) {
        int z = zone_of(b);
        uint64_t ze = zone_end(z);
        uint64_t c = e < ze ? e : ze;
        if (cnt >= max)
            return (size_t)-1;
        out[cnt].base = b; out[cnt].end = c; out[cnt].zone = z;
        cnt++;
        b = c;
    }
    return cnt;
}

static size_t build(const struct ax_memmap_entry *in, size_t n, uint32_t type,
                    uint64_t kimg_start, uint64_t kimg_end,
                    struct ax_region *out, size_t max)
{
    /* Pass 1: usable entries, page-aligned inward, into out[] as scratch. */
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) {
        if (in[i].type != type || in[i].length == 0)
            continue;
        uint64_t end = in[i].base + in[i].length;
        if (end < in[i].base)           /* wraps: clamp to the address space */
            end = UINT64_MAX;
        uint64_t b = align_up(in[i].base), e = align_down(end);
        if (b >= e)
            continue;
        if (cnt >= max)
            return (size_t)-1;
        out[cnt].base = b; out[cnt].end = e; out[cnt].zone = 0;
        cnt++;
    }
    sort_ranges(out, cnt);

    /* Pass 2: merge overlapping/adjacent, in place. */
    size_t m = 0;
    for (size_t i = 0; i < cnt; i++) {
        if (m && out[i].base <= out[m - 1].end) {
            if (out[i].end > out[m - 1].end)
                out[m - 1].end = out[i].end;
        } else {
            out[m++] = out[i];
        }
    }
    cnt = m;

    /* Pass 3: carve the kernel image and split at zone boundaries. Output can
     * be larger than the merged list, so stage the merged list in a local copy. */
    if (cnt > AX_MEMMAP_MAX_COPY)
        return (size_t)-1;
    struct ax_region merged[AX_MEMMAP_MAX_COPY];
    for (size_t i = 0; i < cnt; i++)
        merged[i] = out[i];

    int carve = kimg_end > kimg_start;
    uint64_t ks = align_down(kimg_start), ke = align_up(kimg_end);

    size_t w = 0;
    for (size_t i = 0; i < cnt; i++) {
        uint64_t b = merged[i].base, e = merged[i].end;
        if (carve && ks < e && ke > b) {
            if (b < ks && (w = emit(out, w, max, b, ks)) == (size_t)-1)
                return w;
            if (ke < e && (w = emit(out, w, max, ke, e)) == (size_t)-1)
                return w;
        } else if ((w = emit(out, w, max, b, e)) == (size_t)-1) {
            return w;
        }
    }
    return w;
}

size_t ax_memmap_build(const struct ax_memmap_entry *in, size_t n,
                       uint64_t kimg_start, uint64_t kimg_end,
                       struct ax_region *out, size_t max)
{
    return build(in, n, AX_MEM_USABLE, kimg_start, kimg_end, out, max);
}

size_t ax_memmap_build_reclaimable(const struct ax_memmap_entry *in, size_t n,
                                   struct ax_region *out, size_t max)
{
    return build(in, n, AX_MEM_BOOTLOADER_RECLAIMABLE, 0, 0, out, max);
}

void ax_pmm_stats_from_regions(struct ax_memmap_stats *s, const struct ax_region *r, size_t n)
{
    *s = (struct ax_memmap_stats){0};
    for (size_t i = 0; i < n; i++) {
        uint64_t pages = (r[i].end - r[i].base) / PAGE_SZ;
        s->total_pages += pages;
        s->zone_total[r[i].zone] += pages;
        s->free_pages[r[i].zone] += pages;
    }
}

/* Minimal formatter so the pure part needs no libc. */
static size_t put_str(char *buf, size_t size, size_t pos, const char *s)
{
    while (*s) { if (pos + 1 < size) buf[pos] = *s; pos++; s++; }
    return pos;
}
static size_t put_u64(char *buf, size_t size, size_t pos, uint64_t v)
{
    char t[21]; size_t k = 0;
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (k) { char c = t[--k]; if (pos + 1 < size) buf[pos] = c; pos++; }
    return pos;
}

size_t ax_pmm_stats_line(const struct ax_memmap_stats *s, char *buf, size_t size)
{
    size_t p = 0;
    p = put_str(buf, size, p, "pmm: total=");  p = put_u64(buf, size, p, s->total_pages);
    p = put_str(buf, size, p, " free=");       p = put_u64(buf, size, p, s->free_pages[0] + s->free_pages[1] + s->free_pages[2]);
    p = put_str(buf, size, p, " low1m=");      p = put_u64(buf, size, p, s->free_pages[AX_ZONE_LOW1M]);
    p = put_str(buf, size, p, " dma32=");      p = put_u64(buf, size, p, s->free_pages[AX_ZONE_DMA32]);
    p = put_str(buf, size, p, " normal=");     p = put_u64(buf, size, p, s->free_pages[AX_ZONE_NORMAL]);
    if (size) buf[p < size ? p : size - 1] = '\0';
    return p < size ? p : (size ? size - 1 : 0);
}

#ifndef AX_HOST_TEST
#include <ax/printk.h>

size_t ax_memmap_boot(uint64_t kimg_start, uint64_t kimg_end, struct ax_region *out, size_t max)
{
    size_t n = ax_boot_memmap_count();
    if (n == 0)
        return 0;
    /* Copy out of the accessor so ax_memmap_build sees a flat array. */
    struct ax_memmap_entry tmp[AX_MEMMAP_MAX_COPY];
    if (n > AX_MEMMAP_MAX_COPY)
        return (size_t)-1;
    for (size_t i = 0; i < n; i++)
        tmp[i] = *ax_boot_memmap_entry(i);
    return ax_memmap_build(tmp, n, kimg_start, kimg_end, out, max);
}

void ax_pmm_dump(const struct ax_memmap_stats *s)
{
    char line[96];
    ax_pmm_stats_line(s, line, sizeof line);
    printk("%s\n", line);
}
#endif
