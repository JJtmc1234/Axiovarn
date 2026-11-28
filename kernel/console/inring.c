/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdatomic.h>
#include <ax/inring.h>

#define MASK (AX_RING_SIZE - 1u)

void ax_ring_init(struct ax_ring *r)
{
    atomic_store(&r->head, 0);
    atomic_store(&r->tail, 0);
    atomic_store(&r->drops, 0);
}

int ax_ring_put(struct ax_ring *r, uint8_t c)
{
    uint32_t h = atomic_load_explicit(&r->head, memory_order_relaxed);
    uint32_t t = atomic_load_explicit(&r->tail, memory_order_acquire);
    if (h - t >= AX_RING_SIZE) {
        atomic_fetch_add_explicit(&r->drops, 1, memory_order_relaxed);
        return 0;
    }
    r->buf[h & MASK] = c;
    atomic_store_explicit(&r->head, h + 1, memory_order_release);
    return 1;
}

int ax_ring_get(struct ax_ring *r, uint8_t *c)
{
    uint32_t t = atomic_load_explicit(&r->tail, memory_order_relaxed);
    uint32_t h = atomic_load_explicit(&r->head, memory_order_acquire);
    if (h == t)
        return 0;
    *c = r->buf[t & MASK];
    atomic_store_explicit(&r->tail, t + 1, memory_order_release);
    return 1;
}

size_t ax_ring_count(const struct ax_ring *r)
{
    return atomic_load_explicit(&r->head, memory_order_acquire) -
           atomic_load_explicit(&r->tail, memory_order_acquire);
}

uint32_t ax_ring_drops(const struct ax_ring *r)
{
    return atomic_load_explicit(&r->drops, memory_order_relaxed);
}

/* ---- console input ---- */

static struct ax_ring rings[AX_CONIN_NSRC];
static unsigned next_src;
static struct ax_conin_hooks hooks;

void ax_conin_init(void)
{
    for (unsigned i = 0; i < AX_CONIN_NSRC; i++)
        ax_ring_init(&rings[i]);
    next_src = 0;
    hooks.wait = hooks.wake = 0;
}

void ax_conin_set_hooks(const struct ax_conin_hooks *h)
{
    if (h) hooks = *h; else hooks.wait = hooks.wake = 0;
}

int ax_conin_put(enum ax_conin_src src, uint8_t c)
{
    if ((unsigned)src >= AX_CONIN_NSRC)
        return 0;
    int ok = ax_ring_put(&rings[src], c);
    if (ok && hooks.wake)
        hooks.wake();
    return ok;
}

size_t ax_conin_avail(void)
{
    size_t n = 0;
    for (unsigned i = 0; i < AX_CONIN_NSRC; i++)
        n += ax_ring_count(&rings[i]);
    return n;
}

uint32_t ax_conin_drops(void)
{
    uint32_t n = 0;
    for (unsigned i = 0; i < AX_CONIN_NSRC; i++)
        n += ax_ring_drops(&rings[i]);
    return n;
}

size_t ax_conin_read_src(enum ax_conin_src src, void *buf, size_t n)
{
    uint8_t *out = buf;
    size_t got = 0;
    if ((unsigned)src >= AX_CONIN_NSRC)
        return 0;
    while (got < n && ax_ring_get(&rings[src], &out[got]))
        got++;
    return got;
}

size_t ax_conin_avail_src(enum ax_conin_src src)
{
    if ((unsigned)src >= AX_CONIN_NSRC)
        return 0;
    return ax_ring_count(&rings[src]);
}

size_t ax_conin_read(void *buf, size_t n)
{
    uint8_t *out = buf;
    size_t got = 0;
    unsigned idle = 0;
    unsigned s = next_src;
    while (got < n && idle < AX_CONIN_NSRC) {
        uint8_t c;
        if (ax_ring_get(&rings[s], &c)) {
            out[got++] = c;
            idle = 0;
        } else {
            idle++;
        }
        s = (s + 1) % AX_CONIN_NSRC;
    }
    next_src = s;
    return got;
}

size_t ax_conin_read_blocking(void *buf, size_t n)
{
    if (n == 0)
        return 0;
    for (;;) {
        size_t got = ax_conin_read(buf, n);
        if (got)
            return got;
        if (hooks.wait)
            hooks.wait();
        /* no hook: spin and re-poll */
    }
}

size_t ax_conin_read_src_blocking(enum ax_conin_src src, void *buf, size_t n)
{
    if (n == 0 || (unsigned)src >= AX_CONIN_NSRC)
        return 0;
    for (;;) {
        size_t got = ax_conin_read_src(src, buf, n);
        if (got)
            return got;
        if (hooks.wait)
            hooks.wait();
    }
}
