/* SPDX-License-Identifier: MIT */
/* Minimal STRICT parser for one JSONL line (flat object, string/number/true values).
 * Independent of the kernel formatter. Rejects raw control chars, bad escapes, invalid
 * UTF-8, leading zeros and trailing garbage. Test-only; shared by the klog host tests. */
#ifndef KLOG_JSON_CHECK_H
#define KLOG_JSON_CHECK_H
#include <string.h>

/* ---- minimal strict JSON object parser: flat object of string/number values ---- */
struct kv { char key[32]; int is_str; int is_true; char str[512]; unsigned long long num; };
struct obj { struct kv kv[16]; int n; };

static inline int hexv(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Parses a JSON string at *p (on the opening quote). Rejects raw control chars
 * (< 0x20) and bad escapes. Returns 0 on success. */
static inline int parse_str(const char **p, char *out, size_t cap)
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
static inline int parse_line(const char *s, struct obj *o)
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

static inline const struct kv *get(const struct obj *o, const char *key)
{
    for (int i = 0; i < o->n; i++) if (!strcmp(o->kv[i].key, key)) return &o->kv[i];
    return NULL;
}


#endif
