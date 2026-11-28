/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/console.h - Axiovarn console core API.  DRAFT v0 (L03-W01, T007).
 * Owner: L03-W01.  Change requests go to L03-W01 (siblings) or L03.
 * Freestanding: only <stddef.h>/<stdint.h>.  No heap needed.
 *
 * Output:  ax_console_write() fans bytes out to every registered sink.
 *          Bytes are raw (LF stays LF); each sink does its own translation
 *          (serial adds CR before LF, fb terminal feeds its ANSI parser).
 * Input:   backends (serial RX, PS/2 kbd) call ax_console_input_push().
 *          Consumers (shell, line discipline) call ax_console_read().
 *          These are thin wrappers over W09's per-source rings
 *          (ax/inring.h, ax_conin_*); there is no second ring.  Backends
 *          may also call ax_conin_put() directly.
 * Locking: v0 is single-CPU, call from non-IRQ context except
 *          ax_console_input_push(), which is IRQ-safe.
 */
#ifndef AX_CONSOLE_H
#define AX_CONSOLE_H

#include <stddef.h>
#include <stdint.h>
#include <ax/inring.h>

#define AX_CONSOLE_MAX_SINKS 8
#define AX_CONSOLE_POLL_MAX  256  /* max bytes taken per sink per ax_console_poll() */

/* Sink flags */
#define AX_CSINK_SERIAL  0x01u  /* serial-class sink (may be slow)        */
#define AX_CSINK_FB      0x02u  /* framebuffer-class sink                 */
#define AX_CSINK_EARLY   0x04u  /* usable before ax_console_init() done   */

struct ax_console_sink {
    const char *name;                       /* "serial0", "fb0"; required  */
    uint32_t    flags;                      /* AX_CSINK_*                  */
    /* Write len raw bytes.  Must not fail or block indefinitely; drop
     * silently if the device is gone.  Required. */
    void      (*write)(struct ax_console_sink *s, const char *buf, size_t len);
    /* Optional: flush pending output. */
    void      (*flush)(struct ax_console_sink *s);
    /* Optional: non-blocking RX poll, returns a byte 0..255 or -1 if none.
     * ax_console_poll() drains these into the input ring (polling mode).
     * IRQ-driven backends leave this NULL and call ax_console_input_push(). */
    int       (*read_byte)(struct ax_console_sink *s);
    /* Optional, serial-class sinks only: write RAW bytes, no translation
     * (no CR insertion; the caller does ONLCR).  Returns bytes written.
     * Used by ax_console_write_serial().  A sink with write_raw == NULL is
     * skipped there: the core never falls back to write(), which would add
     * CR and corrupt a raw stream. */
    size_t    (*write_raw)(struct ax_console_sink *s, const char *buf, size_t len);
    void       *priv;                       /* backend private data        */
    /* core-private, do not touch: */
    uint8_t     registered;
};

/* Return codes (negative = error) */
#define AX_CON_OK        0
#define AX_CON_EINVAL   (-1)  /* null sink, null name or null write        */
#define AX_CON_EFULL    (-2)  /* registry full                             */
#define AX_CON_EEXIST   (-3)  /* sink already registered                   */
#define AX_CON_ENOENT   (-4)  /* sink not registered                       */
#define AX_CON_EAGAIN   (-5)  /* non-blocking read and no data             */

/* Reset the registry.  Called once by kernel entry. */
void ax_console_init(void);

/* Registry.  The sink struct must outlive its registration. */
int  ax_console_register(struct ax_console_sink *s);
int  ax_console_unregister(struct ax_console_sink *s);
size_t ax_console_sink_count(void);

/* Output fan-out. Returns len. */
size_t ax_console_write(const char *buf, size_t len);
/* Like ax_console_write() but skips sinks flagged AX_CSINK_SERIAL.  Used by
 * the log glue when a previous log sink already writes the serial port. */
/* Raw bytes to AX_CSINK_SERIAL sinks that implement write_raw (no CR
 * insertion).  Returns the largest count any such sink wrote, 0 if none. */
size_t ax_console_write_serial(const char *buf, size_t len);
size_t ax_console_write_nonserial(const char *buf, size_t len);
size_t ax_console_puts(const char *str);          /* no implicit newline  */
void   ax_console_flush(void);

/* Panic-safe output for ax_panic: lock-free, no allocation, never blocks on
 * the registry.  Writes to every sink slot that holds a sink with a write
 * method, even if the registry is mid-update (a slot is read once through a
 * volatile pointer).  Does not call flush.  May be called before
 * ax_console_init() (then it writes nothing).  Sinks used this way should
 * themselves be polling-safe (no IRQ, no locks) - AX_CSINK_EARLY marks those. */
void   ax_console_emergency_write(const char *s, size_t n);
/* Same guarantees as ax_console_emergency_write (lock-free, no allocation,
 * panic-safe, tolerates NULL/0, safe before ax_console_init) but SKIPS sinks
 * flagged AX_CSINK_SERIAL.  For callers that already wrote the serial port
 * themselves, so bytes are not sent twice on COM1. */
void   ax_console_emergency_write_nonserial(const char *s, size_t n);

/* Input: thin wrappers over ax/inring.h. */
#define AX_CREAD_NONBLOCK 0x01u
/* Push bytes from source src (AX_CONIN_SERIAL / AX_CONIN_KBD).  Each source
 * ring is single-producer: this is IRQ-safe ONLY if exactly one context
 * pushes per source (and not also via ax_console_poll for that source).
 * W09's wake hook runs in the producer's context and must stay short.  IRQ backends may call ax_conin_put() directly.
 * Returns bytes stored (drop-newest). */
size_t ax_console_input_push(enum ax_conin_src src, const uint8_t *buf, size_t len);
/* Returns bytes read (>0).  NONBLOCK and no data: AX_CON_EAGAIN.  Blocking
 * (flags 0) waits through the ax_conin hooks.  len == 0 returns 0. */
long   ax_console_read(void *buf, size_t len, unsigned flags);
size_t ax_console_input_avail(void);
/* Single-consumer convention: the input rings have ONE consumer.  A consumer
 * that wants exclusive input (e.g. the tty layer) calls ax_console_input_claim():
 * 0 on success, -1 if already claimed.  The core cannot identify callers, so
 * ax_console_read() from anyone else still works; it is a convention that
 * only the claimer reads while claimed (the debug shell / console_start must
 * check ax_console_input_claimed() and stay off the rings).  ax_console_poll()
 * is a producer and is unaffected by claims. */
int    ax_console_input_claim(void);
void   ax_console_input_release(void);
int    ax_console_input_claimed(void);   /* 1 if claimed, else 0 */

/* Per-source reads and claims (for a /dev/ttyS0 separate from /dev/console).
 * ax_console_read_src() reads ONLY that source's ring; flags and returns as
 * ax_console_read().  ax_console_read_serial() is read_src(AX_CONIN_SERIAL).
 * Per-source claim: 0 ok, -1 if that source (or the global claim) is held.
 * The global claim above claims ALL sources: it fails if any source is
 * claimed, and per-source claims fail while it is held.  Release of the global
 * claim releases all sources.  Convention: the console tty claims all by
 * default; if ttyS0 binds, tty code claims per source instead. */
long   ax_console_read_src(enum ax_conin_src src, void *buf, size_t len, unsigned flags);
long   ax_console_read_serial(void *buf, size_t len, unsigned flags);
int    ax_console_input_claim_src(enum ax_conin_src src);
void   ax_console_input_release_src(enum ax_conin_src src);
int    ax_console_input_claimed_src(enum ax_conin_src src);
/* Poll every sink's read_byte() and push into the ring of the source implied
 * by its flags (AX_CSINK_SERIAL -> AX_CONIN_SERIAL, else AX_CONIN_KBD).
 * At most AX_CONSOLE_POLL_MAX bytes per sink per call, so a stuck RX line
 * cannot hang the caller.  Returns bytes pushed.
 * SINGLE PRODUCER RULE: ax_console_poll() is the producer for every source
 * it feeds.  A sink with read_byte must be the only producer for its source:
 * do not also push that source from an IRQ (e.g. a keyboard sink with
 * read_byte plus W08's IRQ pushing AX_CONIN_KBD would be two producers).
 * Use either read_byte polling or IRQ pushes per source, never both. */
size_t ax_console_poll(void);

/* Log glue: printk()/ax_log() emit one char at a time through the single
 * sink set with ax_log_set_sink() (ax/printk.h).
 * ax_console_log_attach() installs a sink that fans each char out to the
 * console sinks.  The previous sink is read once through ax_log_get_sink()
 * (weak reference, no macro: if the getter is not linked in, the previous sink
 * is treated as NULL).  If one exists it is chained: the
 * previous sink gets every char (it already writes serial) and the console
 * gets it via ax_console_write_nonserial(), so serial sees no duplicates.
 * With no previous sink, every console sink gets the char.
 * Calling attach again is a no-op (never chains onto our own sink).
 * ax_console_log_attach_with_prev() is the testable core: prev may be NULL.
 * Call after at least one sink is registered. */
void   ax_console_log_attach(void);
void   ax_console_log_attach_with_prev(void (*prev)(char));
void   ax_console_log_write(const char *line, size_t len);

#endif /* AX_CONSOLE_H */
