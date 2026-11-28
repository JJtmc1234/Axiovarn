/* SPDX-License-Identifier: MIT */
/* Host tests for the kernel log core (ring buffer) and JSONL formatter (T011).
 * Run: tests/klog/run.sh. These run on the host, NOT in QEMU, and prove only the
 * pure logic in kernel/log/klog_core.c. Every output line is checked by an
 * independent strict JSON parser written here, so the formatter is not graded by
 * itself. Schema keys (seq, ts, lvl, cpu, sub, msg) follow W02's provisional
 * shape; if W01's docs/klog-design.md changes them, edit the K_* macros. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ax/klog_core.h>
#include "nodump.h"

#define K_SEQ "seq"
#define K_TS  "ts"
#define K_LVL "lvl"
#define K_CPU "cpu"
#define K_SUB "sub"
#define K_MSG "msg"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

/* ---- minimal strict JSON object parser: flat object of string/number values ---- */
struct kv { char key[32]; int is_str; int is_true; char str[512]; unsigned long long num; };
struct obj { struct kv kv[16]; int n; };

static int hexv(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Parses a JSON string at *p (on the opening quote). Rejects raw control chars
 * (< 0x20) and bad escapes. Returns 0 on success. */
static int parse_str(const char **p, char *out, size_t cap)
{
    size_t n = 0;
    const unsigned char *s = (const unsigned char *)*p;
    if (*s++ != '"') return -1;
    for (;; s++) {
        if (*s == 0 || *s < 0x20) return -1;
        if (*s == '"') { s++; break; }
        int c = *s;
        if (c >= 0x80) {   /* raw bytes must be well-formed UTF-8 (RFC 3629) */
            int len = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc2 ? 2 : 0;
            if (!len || c > 0xf4) return -1;
            if (out && n + (size_t)len >= cap) return -1;
            if (c == 0xe0 && s[1] < 0xa0) return -1;
            if (c == 0xed && s[1] > 0x9f) return -1;
            if (c == 0xf0 && s[1] < 0x90) return -1;
            if (c == 0xf4 && s[1] > 0x8f) return -1;
            out[n++] = (char)c;
            for (int i = 1; i < len; i++) {
                if ((s[i] & 0xc0) != 0x80) return -1;
                out[n++] = (char)s[i];
            }
            s += len - 1;
            continue;
        }
        if (c == '\\') {
            s++;
            switch (*s) {
            case '"': c = '"'; break;
            case '\\': c = '\\'; break;
            case '/': c = '/'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'u': {
                int v = 0;
                for (int i = 1; i <= 4; i++) {
                    int h = hexv(s[i]);
                    if (h < 0) return -1;
                    v = v * 16 + h;
                }
                if (v > 0xff) return -1;   /* test inputs only use <= 0xff */
                c = v; s += 4; break;
            }
            default: return -1;
            }
        }
        if (n + 1 >= cap) return -1;
        out[n++] = (char)c;
    }
    out[n] = 0;
    *p = (const char *)s;
    return 0;
}

/* Parses exactly one object followed by "\n" and then end of string. */
static int parse_line(const char *s, struct obj *o)
{
    o->n = 0;
    if (*s++ != '{') return -1;
    for (;;) {
        struct kv *k = &o->kv[o->n];
        if (o->n >= 16) return -1;
        if (parse_str(&s, k->key, sizeof k->key)) return -1;
        if (*s++ != ':') return -1;
        k->is_true = 0;
        if (!strncmp(s, "true", 4)) {
            k->is_str = 0; k->is_true = 1; k->num = 1; s += 4;
        } else if (*s == '"') {
            k->is_str = 1;
            if (parse_str(&s, k->str, sizeof k->str)) return -1;
        } else {
            k->is_str = 0;
            if (*s < '0' || *s > '9') return -1;
            if (*s == '0' && s[1] >= '0' && s[1] <= '9') return -1; /* leading zero */
            k->num = 0;
            while (*s >= '0' && *s <= '9') k->num = k->num * 10 + (*s++ - '0');
        }
        o->n++;
        if (*s == ',') { s++; continue; }
        if (*s == '}') { s++; break; }
        return -1;
    }
    if (*s++ != '\n') return -1;
    return *s == 0 ? 0 : -1;
}

static const struct kv *get(const struct obj *o, const char *key)
{
    for (int i = 0; i < o->n; i++) if (!strcmp(o->kv[i].key, key)) return &o->kv[i];
    return NULL;
}

/* ---- helpers ---- */
static struct klog_record make(u64 seq, u64 ts, u16 cpu, u8 lvl, const char *sub, const char *msg)
{
    struct klog_record r;
    memset(&r, 0, sizeof r);
    r.seq = seq; r.ts_ns = ts; r.cpu = cpu; r.level = lvl;
    strncpy(r.subsys, sub, sizeof r.subsys - 1);
    strncpy(r.msg, msg, sizeof r.msg - 1);
    return r;
}

/* Format and verify that the output parses and round-trips msg/sub exactly. */
static void roundtrip(const char *sub, const char *msg, int line)
{
    char buf[1024];
    struct obj o;
    struct klog_record r = make(42, 123456789ULL, 3, KLOG_WARN, sub, msg);
    int n = klog_format_json(&r, buf, sizeof buf);
    if (n <= 0 || parse_line(buf, &o)) {
        printf("FAIL line %d: unparsable output for msg \"%s\": %s", line, msg, buf);
        fails++; checks++;
        return;
    }
    checks++;
    CHECK((size_t)n == strlen(buf));
    CHECK(o.n > 0 && !strcmp(o.kv[0].key, "v") && !o.kv[0].is_str && o.kv[0].num == 1); /* design 7a: "v":1 first */
    CHECK(buf[n - 1] == '\n');
    CHECK(strchr(buf, '\n') == buf + n - 1);     /* exactly one newline: JSONL */
    const struct kv *m = get(&o, K_MSG), *s = get(&o, K_SUB);
    CHECK(m && m->is_str && !strcmp(m->str, msg));
    CHECK(s && s->is_str && !strcmp(s->str, sub));
}
#define RT(sub, msg) roundtrip(sub, msg, __LINE__)

/* ---- tests ---- */
static void test_format_fields(void)
{
    char buf[256];
    struct obj o;
    struct klog_record r = make(7, 1000, 2, KLOG_ERR, "boot", "hello");
    int n = klog_format_json(&r, buf, sizeof buf);
    CHECK(n > 0 && !parse_line(buf, &o));
    CHECK(get(&o, K_SEQ) && get(&o, K_SEQ)->num == 7);
    CHECK(get(&o, K_TS) && get(&o, K_TS)->num == 1000);
    CHECK(get(&o, K_CPU) && get(&o, K_CPU)->num == 2);
    CHECK(get(&o, K_LVL) && !strcmp(get(&o, K_LVL)->str, "err"));
    static const struct { u8 l; const char *name; } lv[] = {
        { KLOG_ERR, "err" }, { KLOG_WARN, "warn" }, { KLOG_INFO, "info" }, { KLOG_DEBUG, "debug" },
        { KLOG_PANIC, "panic" } };
    for (int i = 0; i < 5; i++) {
        r.level = lv[i].l;
        CHECK(klog_format_json(&r, buf, sizeof buf) > 0 && !parse_line(buf, &o));
        CHECK(!strcmp(get(&o, K_LVL)->str, lv[i].name));
    }
    /* max values must not overflow or truncate numbers */
    r = make(~0ULL, ~0ULL, 0xffff, KLOG_INFO, "x", "y");
    CHECK(klog_format_json(&r, buf, sizeof buf) > 0 && !parse_line(buf, &o));
    CHECK(get(&o, K_SEQ)->num == ~0ULL && get(&o, K_TS)->num == ~0ULL && get(&o, K_CPU)->num == 0xffff);
    r = make(0, 0, 0, KLOG_INFO, "", "");
    CHECK(klog_format_json(&r, buf, sizeof buf) > 0 && !parse_line(buf, &o));
    CHECK(get(&o, K_SEQ)->num == 0 && !strcmp(get(&o, K_MSG)->str, ""));
}

static void test_escaping(void)
{
    RT("boot", "plain text");
    RT("boot", "say \"hi\"");
    RT("boot", "back\\slash");
    RT("boot", "\\\"\\\"");
    RT("boot", "line1\nline2");
    RT("boot", "cr\rlf\n");
    RT("boot", "tab\there");
    RT("boot", "bell\a ff\f bs\b");
    RT("boot", "ctl\x01\x02\x1f end");
    RT("boot", "del\x7f end");
    RT("boot", "/slash/ok");
    RT("boot", "{\"json\":\"inside\",\"a\":[1,2]}");   /* msg that looks like JSON */
    RT("a\"b\\c\n", "sub field is escaped too");
    RT("boot", "caf\xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80"); /* valid UTF-8 passes through */
    /* design 7a: invalid UTF-8 bytes are escaped as \u00XX, so output stays valid JSON/UTF-8 */
    RT("boot", "bad\xff\xfe byte");
    RT("boot", "trunc\xc3");              /* lone lead byte at end */
    RT("boot", "\x80 stray continuation");
    RT("boot", "overlong \xc0\x80 and surrogate \xed\xa0\x80");
    /* every control byte 0x01..0x1f alone must yield valid JSON */
    for (int c = 1; c < 0x20; c++) {
        char m[4] = { 'a', (char)c, 'b', 0 };
        RT("s", m);
    }
}

static void test_truncation(void)
{
    char big[1024], buf[2048];
    struct obj o;
    struct klog_ring r;
    struct klog_record st[4];
    klog_ring_init(&r, st, 4);

    memset(big, 'A', sizeof big - 1); big[sizeof big - 1] = 0;
    CHECK(klog_ring_push(&r, 1, 0, KLOG_INFO, "averyveryverylongsubsystemname", big) == 1);
    const struct klog_record *g = klog_ring_get(&r, 0);
    CHECK(g != NULL);
    if (g) {
        CHECK(strlen(g->msg) == KLOG_MSG_MAX - 1);        /* truncated, not overflowed */
        CHECK(strlen(g->subsys) == KLOG_SUBSYS_MAX - 1);
        CHECK(g->msg[KLOG_MSG_MAX - 1] == 0 && g->subsys[KLOG_SUBSYS_MAX - 1] == 0);
        CHECK(klog_format_json(g, buf, sizeof buf) > 0 && !parse_line(buf, &o));
        CHECK(g->flags & KLOG_F_TRUNC);
        CHECK(get(&o, "trunc") && get(&o, "trunc")->is_true);
        CHECK(o.n > 2 && !strcmp(o.kv[o.n - 1].key, "trunc"));   /* "trunc" follows msg */
        CHECK(get(&o, K_SUB) && !strcmp(get(&o, K_SUB)->str, "averyveryverylo"));
    }
    /* exactly max-1 chars survives untouched; max chars loses the last one */
    memset(big, 'B', KLOG_MSG_MAX - 1); big[KLOG_MSG_MAX - 1] = 0;
    klog_ring_push(&r, 2, 0, KLOG_INFO, "s", big);
    g = klog_ring_get(&r, 1);
    CHECK(g && strlen(g->msg) == KLOG_MSG_MAX - 1 && !strcmp(g->msg, big));
    CHECK(g && !(g->flags & KLOG_F_TRUNC));      /* exactly fits: not truncated */
    memset(big, 'C', KLOG_MSG_MAX); big[KLOG_MSG_MAX] = 0;
    klog_ring_push(&r, 3, 0, KLOG_INFO, "s", big);
    g = klog_ring_get(&r, 2);
    CHECK(g && strlen(g->msg) == KLOG_MSG_MAX - 1 && (g->flags & KLOG_F_TRUNC));
    /* NULL subsys/msg must not crash */
    klog_ring_push(&r, 4, 0, KLOG_INFO, NULL, NULL);
    g = klog_ring_get(&r, 3);
    CHECK(g && g->msg[0] == 0 && !strcmp(g->subsys, "core"));   /* NULL/empty subsys -> "core" */
    /* worst-case escaping: all control chars -> 6 bytes each; must still fit documented size */
    struct klog_record w;
    memset(&w, 0, sizeof w);
    memset(w.msg, 0x01, KLOG_MSG_MAX - 1);
    memset(w.subsys, 0x01, KLOG_SUBSYS_MAX - 1);
    int n = klog_format_json(&w, buf, sizeof buf);
    CHECK(n > 0 && !parse_line(buf, &o));
    CHECK(n > 0 && get(&o, K_MSG) && strlen(get(&o, K_MSG)->str) == KLOG_MSG_MAX - 1);
}

static void test_subsys_sanitize(void)
{
    /* design: sub is sanitized to [a-z0-9_]; NULL/empty -> "core". Output must stay valid JSON. */
    static const char *in[] = { "boot", "Net-Dev", "a\"b\\c\n", "caf\xc3\xa9", "", "UPPER", "a b" };
    for (unsigned i = 0; i < sizeof in / sizeof *in; i++) {
        char buf[512]; struct obj o;
        struct klog_ring r; struct klog_record st[2];
        klog_ring_init(&r, st, 2);
        klog_ring_push(&r, 1, 0, KLOG_INFO, in[i], "m");
        CHECK(klog_format_json(klog_ring_get(&r, 0), buf, sizeof buf) > 0 && !parse_line(buf, &o));
        const struct kv *sub = get(&o, K_SUB);
        CHECK(sub && sub->is_str && sub->str[0]);
        for (const char *c = sub ? sub->str : ""; *c; c++)
            CHECK((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_');
    }
}

static void test_buffer_limits(void)
{
    char full[1024];
    struct klog_record r = make(12345, 99999, 1, KLOG_INFO, "net", "quote\" and \\ and \n done");
    int need = klog_format_json(&r, full, sizeof full);
    CHECK(need > 0);
    /* every size smaller than needed: -1, no write past size, never unterminated */
    for (int size = 0; size <= need; size++) {
        char *p = malloc((size_t)size + 16);
        memset(p, 0x5a, (size_t)size + 16);
        int n = klog_format_json(&r, p, (size_t)size);
        if (size > need) { CHECK(n == need); }
        else if (size == need) {
            CHECK(n == -1);   /* needs room for the NUL as well; documented length excludes NUL */
        } else CHECK(n == -1);
        for (int i = size; i < size + 16; i++) if ((unsigned char)p[i] != 0x5a) { CHECK(!"wrote past buffer"); break; }
        if (size > 0) {
            int term = 0;
            for (int i = 0; i < size; i++) if (p[i] == 0) { term = 1; break; }
            CHECK(term);       /* NUL-terminated whenever size > 0 */
        }
        free(p);
    }
    /* exactly need+1 works */
    char *p = malloc((size_t)need + 17);
    memset(p, 0x5a, (size_t)need + 17);
    CHECK(klog_format_json(&r, p, (size_t)need + 1) == need);
    CHECK(p[need] == 0 && (unsigned char)p[need + 1] == 0x5a);
    free(p);
    CHECK(klog_format_json(&r, NULL, 10) == -1);
    CHECK(klog_format_json(&r, full, 0) == -1);
}

static void test_ring_basic(void)
{
    struct klog_ring r;
    struct klog_record st[4], out;
    klog_ring_init(&r, st, 4);
    CHECK(klog_ring_first_seq(&r) == klog_ring_next_seq(&r));   /* empty */
    CHECK(klog_ring_next_seq(&r) == 1);
    CHECK(klog_ring_get(&r, 0) == NULL);
    CHECK(klog_ring_read(&r, 1, &out) == KLOG_E_NOTYET);
    for (u64 i = 1; i <= 3; i++) CHECK(klog_ring_push(&r, i * 10, 0, KLOG_INFO, "t", "m") == i);
    CHECK(r.count == 3 && r.dropped == 0);
    CHECK(klog_ring_first_seq(&r) == 1 && klog_ring_next_seq(&r) == 4);
    CHECK(klog_ring_get(&r, 0) && klog_ring_get(&r, 0)->seq == 1);
    CHECK(klog_ring_get(&r, 2) && klog_ring_get(&r, 2)->seq == 3);
    CHECK(klog_ring_get(&r, 3) == NULL);
    CHECK(klog_ring_read(&r, 2, &out) == KLOG_OK && out.seq == 2 && out.ts_ns == 20);
    CHECK(klog_ring_read(&r, 4, &out) == KLOG_E_NOTYET);
    CHECK(klog_ring_read(&r, 0, &out) == KLOG_E_OVERWRITTEN || klog_ring_read(&r, 0, &out) == KLOG_OK);
    CHECK(klog_ring_find_seq(&r, 0) == 0 && klog_ring_find_seq(&r, 2) == 1);
    CHECK(klog_ring_find_seq(&r, 4) == r.count);
    /* cap 0 ring: push is a no-op returning 0, no crash */
    struct klog_ring z;
    klog_ring_init(&z, NULL, 0);
    CHECK(klog_ring_push(&z, 1, 0, KLOG_INFO, "a", "b") == 0);
    CHECK(klog_ring_get(&z, 0) == NULL);
    /* cap 1 ring */
    struct klog_ring o1; struct klog_record s1[1];
    klog_ring_init(&o1, s1, 1);
    klog_ring_push(&o1, 1, 0, KLOG_INFO, "a", "one");
    klog_ring_push(&o1, 2, 0, KLOG_INFO, "a", "two");
    CHECK(o1.count == 1 && klog_ring_first_seq(&o1) == 2 && o1.dropped == 1);
    CHECK(klog_ring_get(&o1, 0) && !strcmp(klog_ring_get(&o1, 0)->msg, "two"));
}

static void test_wraparound(void)
{
    enum { CAP = 5, N = 23 };
    struct klog_ring r;
    struct klog_record st[CAP], out;
    char m[16];
    klog_ring_init(&r, st, CAP);
    for (int i = 1; i <= N; i++) {
        snprintf(m, sizeof m, "msg%d", i);
        CHECK(klog_ring_push(&r, (u64)i, 0, KLOG_INFO, "w", m) == (u64)i);
        /* invariants after every push */
        CHECK(r.count == (u32)(i < CAP ? i : CAP));
        CHECK(klog_ring_next_seq(&r) == (u64)i + 1);
        CHECK(klog_ring_next_seq(&r) - klog_ring_first_seq(&r) == r.count);
        CHECK(r.dropped == (u64)(i > CAP ? i - CAP : 0));
        CHECK(r.head < CAP);
    }
    CHECK(klog_ring_first_seq(&r) == N - CAP + 1);
    for (u32 i = 0; i < CAP; i++) {   /* oldest-first, contiguous, content matches seq */
        const struct klog_record *g = klog_ring_get(&r, i);
        snprintf(m, sizeof m, "msg%d", N - CAP + 1 + (int)i);
        CHECK(g && g->seq == (u64)(N - CAP + 1) + i && !strcmp(g->msg, m));
    }
    CHECK(klog_ring_get(&r, CAP) == NULL);
    CHECK(klog_ring_read(&r, N - CAP, &out) == KLOG_E_OVERWRITTEN);
    CHECK(klog_ring_read(&r, 1, &out) == KLOG_E_OVERWRITTEN);
    CHECK(klog_ring_read(&r, N - CAP + 1, &out) == KLOG_OK && out.seq == N - CAP + 1);
    CHECK(klog_ring_read(&r, N, &out) == KLOG_OK && out.seq == N);
    CHECK(klog_ring_read(&r, N + 1, &out) == KLOG_E_NOTYET);
    CHECK(klog_ring_find_seq(&r, 1) == 0);               /* older than oldest: first valid */
    CHECK(klog_ring_find_seq(&r, N) == CAP - 1);
    CHECK(klog_ring_find_seq(&r, N + 1) == r.count);
    /* every record still formats to valid JSON after wrapping */
    for (u32 i = 0; i < CAP; i++) {
        char buf[512]; struct obj o;
        CHECK(klog_format_json(klog_ring_get(&r, i), buf, sizeof buf) > 0 && !parse_line(buf, &o));
    }
}

static void test_overflow_long_run(void)
{
    /* sequence numbers stay strictly monotonic over many multiples of capacity */
    struct klog_ring r; struct klog_record st[7];
    klog_ring_init(&r, st, 7);
    u64 last = 0;
    for (int i = 0; i < 100000; i++) {
        u64 s = klog_ring_push(&r, (u64)i, 0, KLOG_DEBUG, "x", "y");
        if (s != last + 1) { CHECK(!"seq not monotonic"); break; }
        last = s;
    }
    CHECK(r.dropped == 100000 - 7 && r.count == 7 && klog_ring_first_seq(&r) == 100000 - 6);
}

int main(void)
{
    test_format_fields();
    test_escaping();
    test_truncation();
    test_subsys_sanitize();
    test_buffer_limits();
    test_ring_basic();
    test_wraparound();
    test_overflow_long_run();
    printf("klog host tests (NOT run in QEMU): %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
