/* SPDX-License-Identifier: GPL-3.0-only */
/* Console core: sink registry and write fan-out. L03-W01 */
#include <ax/console.h>

static struct ax_console_sink *sinks[AX_CONSOLE_MAX_SINKS];
static size_t nsinks;
static uint8_t src_claimed[AX_CONIN_NSRC];

void ax_console_init(void)
{
    for (size_t i = 0; i < AX_CONSOLE_MAX_SINKS; i++) {
        if (sinks[i]) sinks[i]->registered = 0;
        sinks[i] = 0;
    }
    nsinks = 0;
    for (int i = 0; i < AX_CONIN_NSRC; i++) src_claimed[i] = 0;
    ax_conin_init();
}

int ax_console_register(struct ax_console_sink *s)
{
    if (!s || !s->name || !s->write) return AX_CON_EINVAL;
    if (s->registered) return AX_CON_EEXIST;
    if (nsinks == AX_CONSOLE_MAX_SINKS) return AX_CON_EFULL;
    for (size_t i = 0; i < AX_CONSOLE_MAX_SINKS; i++) {
        if (!sinks[i]) {
            sinks[i] = s;
            s->registered = 1;
            nsinks++;
            return AX_CON_OK;
        }
    }
    return AX_CON_EFULL;
}

int ax_console_unregister(struct ax_console_sink *s)
{
    if (!s) return AX_CON_EINVAL;
    for (size_t i = 0; i < AX_CONSOLE_MAX_SINKS; i++) {
        if (sinks[i] == s) {
            sinks[i] = 0;
            s->registered = 0;
            nsinks--;
            return AX_CON_OK;
        }
    }
    return AX_CON_ENOENT;
}

size_t ax_console_sink_count(void) { return nsinks; }

size_t ax_console_write(const char *buf, size_t len)
{
    if (!buf || !len) return 0;
    for (size_t i = 0; i < AX_CONSOLE_MAX_SINKS; i++)
        if (sinks[i]) sinks[i]->write(sinks[i], buf, len);
    return len;
}

size_t ax_console_write_nonserial(const char *buf, size_t len)
{
    if (!buf || !len) return 0;
    for (size_t i = 0; i < AX_CONSOLE_MAX_SINKS; i++)
        if (sinks[i] && !(sinks[i]->flags & AX_CSINK_SERIAL))
            sinks[i]->write(sinks[i], buf, len);
    return len;
}

size_t ax_console_write_serial(const char *buf, size_t len)
{
    size_t best = 0;
    if (!buf || !len) return 0;
    for (size_t i = 0; i < AX_CONSOLE_MAX_SINKS; i++) {
        struct ax_console_sink *k = sinks[i];
        if (k && (k->flags & AX_CSINK_SERIAL) && k->write_raw) {
            size_t n = k->write_raw(k, buf, len);
            if (n > best) best = n;
        }
    }
    return best;
}

size_t ax_console_puts(const char *str)
{
    size_t n = 0;
    if (!str) return 0;
    while (str[n]) n++;
    return ax_console_write(str, n);
}

void ax_console_flush(void)
{
    for (size_t i = 0; i < AX_CONSOLE_MAX_SINKS; i++)
        if (sinks[i] && sinks[i]->flush) sinks[i]->flush(sinks[i]);
}

void ax_console_log_write(const char *line, size_t len)
{
    ax_console_write(line, len);
}

size_t ax_console_poll(void)
{
    size_t n = 0;
    for (size_t i = 0; i < AX_CONSOLE_MAX_SINKS; i++) {
        struct ax_console_sink *s = sinks[i];
        int c;
        size_t budget = AX_CONSOLE_POLL_MAX;
        if (!s || !s->read_byte) continue;
        while (budget-- && (c = s->read_byte(s)) >= 0) {
            uint8_t b = (uint8_t)c;
            n += ax_console_input_push((s->flags & AX_CSINK_SERIAL) ?
                    AX_CONIN_SERIAL : AX_CONIN_KBD, &b, 1);
        }
    }
    return n;
}

void ax_console_emergency_write(const char *s, size_t n)
{
    if (!s || !n) return;
    for (size_t i = 0; i < AX_CONSOLE_MAX_SINKS; i++) {
        struct ax_console_sink *k = *(struct ax_console_sink * volatile *)&sinks[i];
        if (k && k->write) k->write(k, s, n);
    }
}

void ax_console_emergency_write_nonserial(const char *s, size_t n)
{
    if (!s || !n) return;
    for (size_t i = 0; i < AX_CONSOLE_MAX_SINKS; i++) {
        struct ax_console_sink *k = *(struct ax_console_sink * volatile *)&sinks[i];
        if (k && k->write && !(k->flags & AX_CSINK_SERIAL)) k->write(k, s, n);
    }
}

size_t ax_console_input_push(enum ax_conin_src src, const uint8_t *buf, size_t len)
{
    size_t n = 0;
    if (!buf) return 0;
    while (n < len && ax_conin_put(src, buf[n])) n++;
    return n;
}

long ax_console_read(void *buf, size_t len, unsigned flags)
{
    if (!buf || !len) return 0;
    if (flags & AX_CREAD_NONBLOCK) {
        size_t n = ax_conin_read(buf, len);
        return n ? (long)n : AX_CON_EAGAIN;
    }
    return (long)ax_conin_read_blocking(buf, len);
}

size_t ax_console_input_avail(void) { return ax_conin_avail(); }

int ax_console_input_claim(void)
{
    for (int i = 0; i < AX_CONIN_NSRC; i++)
        if (src_claimed[i]) return -1;
    for (int i = 0; i < AX_CONIN_NSRC; i++)
        src_claimed[i] = 1;
    return 0;
}

void ax_console_input_release(void)
{
    for (int i = 0; i < AX_CONIN_NSRC; i++)
        src_claimed[i] = 0;
}

int ax_console_input_claimed(void)
{
    for (int i = 0; i < AX_CONIN_NSRC; i++)
        if (src_claimed[i]) return 1;
    return 0;
}

int ax_console_input_claim_src(enum ax_conin_src src)
{
    if ((unsigned)src >= AX_CONIN_NSRC) return AX_CON_EINVAL;
    if (src_claimed[src]) return -1;
    src_claimed[src] = 1;
    return 0;
}

void ax_console_input_release_src(enum ax_conin_src src)
{
    if ((unsigned)src < AX_CONIN_NSRC) src_claimed[src] = 0;
}

int ax_console_input_claimed_src(enum ax_conin_src src)
{
    return (unsigned)src < AX_CONIN_NSRC ? src_claimed[src] : 0;
}

long ax_console_read_src(enum ax_conin_src src, void *buf, size_t len, unsigned flags)
{
    if ((unsigned)src >= AX_CONIN_NSRC) return AX_CON_EINVAL;
    if (!buf || !len) return 0;
    if (flags & AX_CREAD_NONBLOCK) {
        size_t n = ax_conin_read_src(src, buf, len);
        return n ? (long)n : AX_CON_EAGAIN;
    }
    return (long)ax_conin_read_src_blocking(src, buf, len);
}

long ax_console_read_serial(void *buf, size_t len, unsigned flags)
{
    return ax_console_read_src(AX_CONIN_SERIAL, buf, len, flags);
}
