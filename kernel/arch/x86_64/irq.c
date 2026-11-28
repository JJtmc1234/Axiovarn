/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * IRQ dispatch framework (T006, L04-W10).
 *
 * Vector table for vectors 32..255, handler registration, vector allocation
 * and dispatch from the common ISR stub (isr.S, W02).
 *
 * Shared-handler policy:
 *  - ax_irq_register() is EXCLUSIVE: it fails with -1 if the vector
 *    already has any handler, and later shared registrations also fail.
 *  - ax_irq_register_shared() lets several handlers chain on one vector, but
 *    only if every handler on it was registered shared. Handlers run in
 *    registration order; each one checks its own device and returns.
 *  - A vector handed out by ax_irq_alloc_vector() is owned by the caller until
 *    it registers on it (or calls ax_irq_free_vector()).
 *  - Vectors 0..31 are CPU exceptions and are never handled here.
 *
 * All errors return -1, as declared in ax/irq.h. ax_irq_alloc_vector() also
 * claims the vector it returns (stricter than the header's "does not reserve").
 *
 * Locking: the table is guarded by disabling local interrupts. Single CPU for
 * now; SMP needs a spinlock around the table (see TODO at irq_lock()).
 */
#include <stdint.h>
#include <stddef.h>
#include <ax/cpu.h>
#include <ax/irq.h>
#include <ax/ioapic.h>
#include <ax/irq_ext.h>

#define IRQ_FIRST       32
#define IRQ_LAST        255
#define IRQ_ALLOC_FIRST 0x30   /* 0x20..0x2F kept for legacy/ISA GSIs */
#define IRQ_POOL        512

enum vstate { V_FREE = 0, V_ALLOCATED, V_EXCLUSIVE, V_SHARED, V_RESERVED };

struct irq_action {
	ax_irq_fn fn;
	void *arg;
	struct irq_action *next;
};

#define ISA_MAX 16

static struct isa_slot {
	void (*handler)(void *ctx);
	void *ctx;
	uint32_t gsi;
	int vector;       /* -1 when unused */
	uint8_t used;
} isa[ISA_MAX];

static struct irq_action pool[IRQ_POOL];
static struct irq_action *free_list;
static int pool_ready;

static struct irq_vec {
	struct irq_action *head;
	uint8_t state;
	ax_irq_frame_fn frame_fn;  /* exclusive frame-switch hook (scheduler tick) */
	void *frame_arg;
	uint8_t was_reserved; /* reservation survives register/unregister cycles */
	uint8_t noeoi;       /* dispatcher must not send EOI (spurious vectors) */
	uint64_t count;      /* times dispatched */
	uint64_t unhandled;  /* dispatched with no handler */
} vtab[256];

#ifdef AX_HOST_TEST   /* host unit tests: no privileged instructions */
static uint64_t irq_lock(void) { return 0; }
static void irq_unlock(uint64_t f) { (void)f; }
#else
static uint64_t irq_lock(void)
{
	uint64_t f;
	__asm__ volatile("pushfq; popq %0; cli" : "=r"(f) :: "memory");
	return f;   /* TODO(SMP): add a spinlock here */
}

static void irq_unlock(uint64_t f)
{
	if (f & (1u << 9))
		__asm__ volatile("sti" ::: "memory");
}
#endif

static void pool_init(void)
{
	for (int i = 0; i < IRQ_POOL - 1; i++)
		pool[i].next = &pool[i + 1];
	pool[IRQ_POOL - 1].next = NULL;
	free_list = &pool[0];
	pool_ready = 1;
}

static int valid(int v);

/* Exclusive hook that may return a different frame to resume (scheduler
 * switch). The dispatcher EOIs BEFORE calling it and never again after, so the
 * hook runs after EOI with IF=0. Returns 0, or -1 if the vector is in use. */
int ax_irq_register_frame(uint8_t vector, ax_irq_frame_fn fn, void *arg)
{
	if (!valid(vector) || !fn)
		return -1;
	uint64_t f = irq_lock();
	struct irq_vec *v = &vtab[vector];
	int rc = 0;
	if (v->head || v->frame_fn || v->state == V_EXCLUSIVE || v->state == V_SHARED)
		rc = -1;
	else {
		v->frame_fn = fn;
		v->frame_arg = arg;
		v->state = V_EXCLUSIVE;
	}
	irq_unlock(f);
	return rc;
}

/* Called once by arch_init() before any registration. Vector 0xFF (LAPIC
 * spurious) is kept out of the allocator; its owner registers it with
 * ax_irq_register_noeoi(). */
void ax_irq_init(void)
{
	uint64_t f = irq_lock();
	for (int i = 0; i < 256; i++)
		vtab[i] = (struct irq_vec){0};
	pool_init();
	vtab[0xFF].state = V_RESERVED;
	vtab[0xFF].was_reserved = 1;
	for (int i = 0; i < ISA_MAX; i++) { isa[i].used = 0; isa[i].vector = -1; }
	irq_unlock(f);
}

static int valid(int v) { return v >= IRQ_FIRST && v <= IRQ_LAST; }

static int do_register(int vector, ax_irq_fn fn, void *arg, int shared, int noeoi)
{
	if (!valid(vector) || !fn)
		return -1;
	uint64_t f = irq_lock();
	if (!pool_ready)
		pool_init();
	struct irq_vec *v = &vtab[vector];
	int rc = 0;
	switch (v->state) {
	case V_RESERVED:
		if (!noeoi) rc = -1;  /* only the no-EOI owner may take a reserved vector */
		break;
	case V_EXCLUSIVE:
		rc = -1; break;
	case V_SHARED:
		if (!shared) rc = -1;
		break;
	default:
		break;
	}
	if (!rc) {
		for (struct irq_action *a = v->head; a; a = a->next)
			if (a->fn == fn && a->arg == arg) { rc = -1; break; }
	}
	if (!rc && !free_list)
		rc = -1;
	if (!rc) {
		struct irq_action *a = free_list;
		free_list = a->next;
		a->fn = fn; a->arg = arg; a->next = NULL;
		struct irq_action **pp = &v->head;
		while (*pp) pp = &(*pp)->next;   /* append: registration order */
		*pp = a;
		v->state = shared ? V_SHARED : V_EXCLUSIVE;
		v->noeoi = noeoi ? 1 : 0;
	}
	irq_unlock(f);
	return rc;
}

int ax_irq_register(uint8_t vector, ax_irq_fn fn, void *arg)
{
	return do_register(vector, fn, arg, 0, 0);
}

int ax_irq_register_shared(uint8_t vector, ax_irq_fn fn, void *arg)
{
	return do_register(vector, fn, arg, 1, 0);
}

/* Exclusive handler for a spurious-type vector: the dispatcher never sends
 * EOI for it; the handler does whatever the hardware needs (PIC 39/47: master
 * EOI only if real; LAPIC spurious: none). Also allowed on reserved vectors. */
int ax_irq_register_noeoi(uint8_t vector, ax_irq_fn fn, void *arg)
{
	return do_register(vector, fn, arg, 0, 1);
}

int ax_irq_unregister(uint8_t vector, ax_irq_fn fn, void *arg)
{
	if (!valid(vector))
		return -1;
	uint64_t f = irq_lock();
	struct irq_vec *v = &vtab[vector];
	int rc = -1;
	for (struct irq_action **pp = &v->head; *pp; pp = &(*pp)->next) {
		struct irq_action *a = *pp;
		if (a->fn == fn && a->arg == arg) {
			*pp = a->next;
			a->next = free_list; free_list = a;
			rc = 0;
			break;
		}
	}
	if (!rc && !v->head) {
		v->state = v->was_reserved ? V_RESERVED : V_FREE;
		v->noeoi = 0;
	}
	irq_unlock(f);
	return rc;
}

/* Mark a vector as owned by the kernel core (spurious, IPIs, timer): never
 * allocated, and registration on it is refused. Use ax_irq_unreserve first to
 * hand it to a normal handler. Returns 0, or -EBUSY if it is in use. */
int ax_irq_reserve(uint8_t vector)
{
	if (!valid(vector))
		return -1;
	uint64_t f = irq_lock();
	int rc = 0;
	if (vtab[vector].state != V_FREE && vtab[vector].state != V_RESERVED)
		rc = -1;
	else {
		vtab[vector].state = V_RESERVED;
		vtab[vector].was_reserved = 1;
	}
	irq_unlock(f);
	return rc;
}

/* Allocate a free vector in 0x30..255. Returns the vector or -1. */
int ax_irq_alloc_vector(void)
{
	uint64_t f = irq_lock();
	int rc = -1;
	for (int i = IRQ_ALLOC_FIRST; i <= IRQ_LAST; i++) {
		if (vtab[i].state == V_FREE) {
			vtab[i].state = V_ALLOCATED;
			rc = i;
			break;
		}
	}
	irq_unlock(f);
	return rc;
}

int ax_irq_free_vector(uint8_t vector)
{
	if (!valid(vector))
		return -1;
	uint64_t f = irq_lock();
	int rc = 0;
	if (vtab[vector].state != V_ALLOCATED)
		rc = -1;
	else
		vtab[vector].state = V_FREE;
	irq_unlock(f);
	return rc;
}

uint64_t ax_irq_count(uint8_t vector)     { return vtab[vector].count; }
uint64_t ax_irq_unhandled(uint8_t vector) { return vtab[vector].unhandled; }

/*
 * Called by the common ISR stub for vectors 32..255 with interrupts off.
 * Runs every handler on the vector, then sends EOI unless the vector was
 * registered with ax_irq_register_noeoi() (spurious vectors).
 * The table is read without the lock: handlers are only added/removed with
 * interrupts disabled on this CPU, and dispatch runs with them disabled.
 */
struct ax_regs *ax_irq_dispatch(struct ax_regs *regs)
{
	unsigned v = (unsigned)regs->vector;
	if (v < IRQ_FIRST || v > IRQ_LAST)
		ax_panic("ax_irq_dispatch: bad vector %u", v);
	struct irq_vec *e = &vtab[v];
	e->count++;
	if (e->frame_fn) {
		ax_irq_eoi();
		struct ax_regs *next = e->frame_fn(regs, e->frame_arg);
		return next ? next : regs;
	}
	if (e->head) {
		for (struct irq_action *a = e->head; a; a = a->next)
			a->fn(regs, a->arg);
	} else {
		e->unhandled++;
	}
	if (!e->noeoi)
		ax_irq_eoi();
	return regs;   /* resume the interrupted frame */
}

/*
 * ISA IRQ convenience layer (used by serial COM1 = IRQ4, i8042 = IRQ1, ...).
 * ISA IRQ -> GSI through the MADT overrides (ax_ioapic_isa_to_gsi), allocate a
 * vector, register a trampoline, route through the I/O APIC (trigger/polarity
 * from the MADT) and unmask. Each ISA IRQ takes one exclusive handler; it runs
 * with IF=0 and EOI is sent by ax_irq_dispatch after it returns.
 */
static void isa_trampoline(struct ax_regs *regs, void *arg)
{
	struct isa_slot *s = arg;
	(void)regs;
	s->handler(s->ctx);
}

int ax_irq_request_isa(unsigned isa_irq, void (*handler)(void *ctx), void *ctx)
{
	if (isa_irq >= ISA_MAX || !handler)
		return -1;
	struct isa_slot *s = &isa[isa_irq];
	uint64_t f = irq_lock();
	int busy = s->used;
	s->used = 1;           /* claim the slot before dropping the lock */
	irq_unlock(f);
	if (busy)
		return -1;

	int vec = ax_irq_alloc_vector();
	if (vec < 0) { s->used = 0; return vec; }
	s->handler = handler; s->ctx = ctx; s->vector = vec;
	s->gsi = ax_ioapic_isa_to_gsi((uint8_t)isa_irq);

	/* Register first, route masked, unmask last: no IRQ can arrive early. */
	int rc = ax_irq_register((uint8_t)vec, isa_trampoline, s);
	if (!rc)
		rc = ax_ioapic_route(s->gsi, (uint8_t)vec,
				     AX_IOAPIC_FROM_MADT | AX_IOAPIC_MASKED);
	if (!rc)
		rc = ax_ioapic_unmask(s->gsi);
	if (rc) {
		ax_ioapic_mask(s->gsi);
		ax_irq_unregister((uint8_t)vec, isa_trampoline, s);
		ax_irq_free_vector((uint8_t)vec);
		s->used = 0;
		return rc;
	}
	return 0;
}

void ax_irq_free_isa(unsigned isa_irq)
{
	if (isa_irq >= ISA_MAX)
		return;
	struct isa_slot *s = &isa[isa_irq];
	if (!s->used)
		return;
	ax_ioapic_mask(s->gsi);   /* stop the source before removing the handler */
	ax_irq_unregister((uint8_t)s->vector, isa_trampoline, s);
	ax_irq_free_vector((uint8_t)s->vector);
	s->used = 0;
}
