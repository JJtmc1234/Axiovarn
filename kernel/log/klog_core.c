/* SPDX-License-Identifier: GPL-3.0-only */
#include <ax/klog_core.h>

static int copy_trunc(char *dst, usize n, const char *src)
{
	usize i = 0;

	if (!src)
		src = "";
	while (i + 1 < n && src[i]) {
		dst[i] = src[i];
		i++;
	}
	dst[i] = 0;
	return src[i] != 0; /* 1 if cut */
}

void klog_ring_init(struct klog_ring *r, struct klog_record *storage, u32 cap)
{
	r->recs = storage;
	r->cap = cap;
	r->head = 0;
	r->count = 0;
	r->next_seq = 1;
	r->dropped = 0;
}

u64 klog_ring_push(struct klog_ring *r, u64 ts_ns, u16 cpu, u8 level,
		   const char *subsys, const char *msg)
{
	struct klog_record *rec;

	if (!r->cap)
		return 0;
	rec = &r->recs[r->head];
	rec->seq = r->next_seq++;
	rec->ts_ns = ts_ns;
	rec->cpu = cpu;
	rec->level = level;
	copy_trunc(rec->subsys, sizeof rec->subsys, subsys);
	/* schema: sub is [a-z0-9_]{1,15}, default "core" */
	for (char *p = rec->subsys; *p; p++)
		if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_'))
			*p = '_';
	if (!rec->subsys[0])
		copy_trunc(rec->subsys, sizeof rec->subsys, "core");
	rec->flags = copy_trunc(rec->msg, sizeof rec->msg, msg) ? KLOG_F_TRUNC : 0;
	r->head = (r->head + 1) % r->cap;
	if (r->count < r->cap)
		r->count++;
	else
		r->dropped++;
	return rec->seq;
}

const struct klog_record *klog_ring_get(const struct klog_ring *r, u32 i)
{
	u32 start;

	if (i >= r->count)
		return NULL;
	start = (r->head + r->cap - r->count) % r->cap;
	return &r->recs[(start + i) % r->cap];
}

u32 klog_ring_find_seq(const struct klog_ring *r, u64 want)
{
	u32 lo = 0, hi = r->count;

	/* seq is strictly increasing oldest to newest: binary search. */
	while (lo < hi) {
		u32 mid = lo + (hi - lo) / 2;

		if (klog_ring_get(r, mid)->seq < want)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo;
}

u64 klog_ring_next_seq(const struct klog_ring *r)
{
	return r->next_seq;
}

u64 klog_ring_first_seq(const struct klog_ring *r)
{
	return r->next_seq - r->count;
}

int klog_ring_read(const struct klog_ring *r, u64 seq, struct klog_record *out)
{
	const struct klog_record *p;

	if (seq >= r->next_seq)
		return KLOG_E_NOTYET;
	if (seq < klog_ring_first_seq(r))
		return KLOG_E_OVERWRITTEN;
	p = klog_ring_get(r, (u32)(seq - klog_ring_first_seq(r)));
	*out = *p;
	return KLOG_OK;
}

const char *klog_level_name(u8 level)
{
	switch (level) {
	case KLOG_ERR:   return "err";
	case KLOG_WARN:  return "warn";
	case KLOG_INFO:  return "info";
	case KLOG_DEBUG: return "debug";
	case KLOG_PANIC: return "panic";
	default:         return "unknown";
	}
}

struct out {
	char *buf;
	usize size, len;
	int overflow;
};

static void put_c(struct out *o, char c)
{
	if (o->len + 1 < o->size)
		o->buf[o->len] = c;
	else
		o->overflow = 1;
	o->len++;
}

static void put_s(struct out *o, const char *s)
{
	while (*s)
		put_c(o, *s++);
}

static void put_u(struct out *o, u64 v)
{
	char tmp[20];
	int n = 0;

	do {
		tmp[n++] = '0' + (char)(v % 10);
		v /= 10;
	} while (v);
	while (n)
		put_c(o, tmp[--n]);
}

/* Length of a well-formed UTF-8 sequence at s (n bytes left), else 0.
 * Rejects overlong forms, surrogates and code points above U+10FFFF. */
static int utf8_len(const unsigned char *s, usize n)
{
	unsigned char c = s[0];

	if (c >= 0xC2 && c <= 0xDF)
		return (n >= 2 && (s[1] & 0xC0) == 0x80) ? 2 : 0;
	if (c >= 0xE0 && c <= 0xEF) {
		if (n < 3 || (s[1] & 0xC0) != 0x80 || (s[2] & 0xC0) != 0x80)
			return 0;
		if ((c == 0xE0 && s[1] < 0xA0) || (c == 0xED && s[1] > 0x9F))
			return 0;
		return 3;
	}
	if (c >= 0xF0 && c <= 0xF4) {
		if (n < 4 || (s[1] & 0xC0) != 0x80 || (s[2] & 0xC0) != 0x80 ||
		    (s[3] & 0xC0) != 0x80)
			return 0;
		if ((c == 0xF0 && s[1] < 0x90) || (c == 0xF4 && s[1] > 0x8F))
			return 0;
		return 4;
	}
	return 0;
}

static void put_u00(struct out *o, unsigned char c)
{
	static const char hex[] = "0123456789abcdef";

	put_s(o, "\\u00");
	put_c(o, hex[c >> 4]);
	put_c(o, hex[c & 15]);
}

/* JSON string body: escape " \ and control chars; valid UTF-8 passes through,
 * invalid bytes become \u00XX so the line is always valid JSON and UTF-8. */
static void put_esc(struct out *o, const char *str)
{
	const unsigned char *s = (const unsigned char *)str;
	usize n = 0;

	while (s[n])
		n++;
	for (usize i = 0; i < n;) {
		unsigned char c = s[i];
		int k;

		if (c == '"' || c == '\\') {
			put_c(o, '\\');
			put_c(o, (char)c);
		} else if (c == '\n') {
			put_s(o, "\\n");
		} else if (c == '\r') {
			put_s(o, "\\r");
		} else if (c == '\t') {
			put_s(o, "\\t");
		} else if (c < 0x20 || c == 0x7f) {
			put_u00(o, c);
		} else if (c < 0x80) {
			put_c(o, (char)c);
		} else if ((k = utf8_len(s + i, n - i)) != 0) {
			for (int j = 0; j < k; j++)
				put_c(o, (char)s[i + j]);
			i += (usize)k;
			continue;
		} else {
			put_u00(o, c);
		}
		i++;
	}
}

int klog_format_json(const struct klog_record *rec, char *buf, usize size)
{
	struct out o = { buf, size, 0, 0 };

	if (!buf || !size)
		return -1;
	put_s(&o, "{\"v\":1,\"seq\":");
	put_u(&o, rec->seq);
	put_s(&o, ",\"ts\":");
	put_u(&o, rec->ts_ns);
	put_s(&o, ",\"lvl\":\"");
	put_s(&o, klog_level_name(rec->level));
	put_s(&o, "\",\"sub\":\"");
	put_esc(&o, rec->subsys);
	put_s(&o, "\",\"cpu\":");
	put_u(&o, rec->cpu);
	put_s(&o, ",\"msg\":\"");
	put_esc(&o, rec->msg);
	put_s(&o, "\"");
	if (rec->flags & KLOG_F_TRUNC)
		put_s(&o, ",\"trunc\":true");
	put_s(&o, "}\n");
	if (o.overflow) {
		buf[0] = 0;
		return -1;
	}
	buf[o.len] = 0;
	return (int)o.len;
}
