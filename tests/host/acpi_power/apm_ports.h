// SPDX-License-Identifier: MIT
/* Port I/O recorder for the ACPI power slice (T031-A). Owner: L01-W04. MOCK: no real ports are touched.
 *
 * Code under test calls apm_outb/outw/outl and apm_inb/inw/inl (W02 maps the kernel's port helpers to
 * these in the host build). Every access is logged in order. Reads return scripted values, otherwise the
 * default (all-ones, like a floating bus). A write hook may observe or abort a write: the shutdown path is
 * noreturn, so a test can longjmp out of the hook once the PM1 write it wants has happened.
 * Not thread safe, one global instance. */
#ifndef APM_PORTS_H
#define APM_PORTS_H
#include <stdint.h>
#include <stdio.h>

#define APM_LOG_MAX 256
#define APM_SCRIPT_MAX 16
#define APM_SEQ_MAX 8

struct apm_port_ev {
	uint16_t port;
	uint8_t width;      /* 1, 2 or 4 */
	uint8_t is_write;
	uint32_t val;
};

struct apm_port_script {
	uint16_t port;
	uint8_t width;
	unsigned n, pos;    /* n values; after the last one it repeats the last */
	uint32_t val[APM_SEQ_MAX];
};

struct apm_ports {
	struct apm_port_ev log[APM_LOG_MAX];
	unsigned n;                 /* events stored */
	unsigned dropped;           /* events that did not fit (never silently lost) */
	uint32_t dflt;              /* read value when nothing is scripted, masked to the width */
	struct apm_port_script script[APM_SCRIPT_MAX];
	unsigned nscript;
	void (*hook)(uint16_t port, uint8_t width, uint32_t val, void *ctx);
	void *hook_ctx;
};

static struct apm_ports apm_ports;

static inline void apm_ports_reset(void)
{
	apm_ports = (struct apm_ports){ .dflt = 0xFFFFFFFFu };
}

static inline void apm_ports_set_default(uint32_t v) { apm_ports.dflt = v; }

static inline void apm_ports_set_write_hook(void (*fn)(uint16_t, uint8_t, uint32_t, void *), void *ctx)
{
	apm_ports.hook = fn;
	apm_ports.hook_ctx = ctx;
}

/* Reads of (port, width) return vals[0], vals[1], ... then keep returning the last. 0 on success. */
static inline int apm_ports_script_reads(uint16_t port, uint8_t width, const uint32_t *vals, unsigned n)
{
	struct apm_port_script *s;
	unsigned i;

	if (n == 0 || n > APM_SEQ_MAX || apm_ports.nscript >= APM_SCRIPT_MAX)
		return -1;
	s = &apm_ports.script[apm_ports.nscript++];
	s->port = port;
	s->width = width;
	s->n = n;
	s->pos = 0;
	for (i = 0; i < n; i++)
		s->val[i] = vals[i];
	return 0;
}

static inline void apm_ports_log(uint16_t port, uint8_t width, int is_write, uint32_t val)
{
	if (apm_ports.n < APM_LOG_MAX)
		apm_ports.log[apm_ports.n++] = (struct apm_port_ev){ port, width, (uint8_t)is_write, val };
	else
		apm_ports.dropped++;
}

static inline uint32_t apm_mask(uint8_t width)
{
	return width == 1 ? 0xFFu : width == 2 ? 0xFFFFu : 0xFFFFFFFFu;
}

static inline void apm_port_write(uint16_t port, uint8_t width, uint32_t val)
{
	val &= apm_mask(width);
	apm_ports_log(port, width, 1, val);
	if (apm_ports.hook)
		apm_ports.hook(port, width, val, apm_ports.hook_ctx);
}

static inline uint32_t apm_port_read(uint16_t port, uint8_t width)
{
	unsigned i;
	uint32_t v = apm_ports.dflt;

	for (i = 0; i < apm_ports.nscript; i++) {
		struct apm_port_script *s = &apm_ports.script[i];

		if (s->port == port && s->width == width) {
			v = s->val[s->pos];
			if (s->pos + 1 < s->n)
				s->pos++;
			break;
		}
	}
	v &= apm_mask(width);
	apm_ports_log(port, width, 0, v);
	return v;
}

static inline void apm_outb(uint16_t p, uint8_t v)  { apm_port_write(p, 1, v); }
static inline void apm_outw(uint16_t p, uint16_t v) { apm_port_write(p, 2, v); }
static inline void apm_outl(uint16_t p, uint32_t v) { apm_port_write(p, 4, v); }
static inline uint8_t  apm_inb(uint16_t p) { return (uint8_t)apm_port_read(p, 1); }
static inline uint16_t apm_inw(uint16_t p) { return (uint16_t)apm_port_read(p, 2); }
static inline uint32_t apm_inl(uint16_t p) { return apm_port_read(p, 4); }

/* ---- queries over the log ---- */
static inline unsigned apm_writes_to(uint16_t port)
{
	unsigned i, c = 0;

	for (i = 0; i < apm_ports.n; i++)
		if (apm_ports.log[i].is_write && apm_ports.log[i].port == port)
			c++;
	return c;
}

static inline unsigned apm_reads_from(uint16_t port)
{
	unsigned i, c = 0;

	for (i = 0; i < apm_ports.n; i++)
		if (!apm_ports.log[i].is_write && apm_ports.log[i].port == port)
			c++;
	return c;
}

/* Last write to port into *val (and *width if non-NULL). 1 if there was one, else 0. */
static inline int apm_last_write(uint16_t port, uint32_t *val, uint8_t *width)
{
	unsigned i;

	for (i = apm_ports.n; i-- > 0;) {
		if (apm_ports.log[i].is_write && apm_ports.log[i].port == port) {
			if (val)
				*val = apm_ports.log[i].val;
			if (width)
				*width = apm_ports.log[i].width;
			return 1;
		}
	}
	return 0;
}

/* Index in the log of the first write to port, or -1. Lets a test check ordering (e.g. SMI_CMD
 * ACPI_ENABLE comes before the PM1a SLP_EN write). */
static inline int apm_first_write_index(uint16_t port)
{
	unsigned i;

	for (i = 0; i < apm_ports.n; i++)
		if (apm_ports.log[i].is_write && apm_ports.log[i].port == port)
			return (int)i;
	return -1;
}

static inline void apm_ports_dump(FILE *f)
{
	unsigned i;

	for (i = 0; i < apm_ports.n; i++)
		fprintf(f, "  port %s%u 0x%04x %s 0x%x\n", "", (unsigned)apm_ports.log[i].width * 8,
			apm_ports.log[i].port, apm_ports.log[i].is_write ? "<-" : "->", apm_ports.log[i].val);
	if (apm_ports.dropped)
		fprintf(f, "  (%u events dropped, log full)\n", apm_ports.dropped);
}
#endif
