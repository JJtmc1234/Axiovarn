<!-- SPDX-License-Identifier: GPL-3.0-only -->
# Kernel structured log (klog) and dmesg, design v1

Task T011. Author L14-W01. Status: DRAFT for L14 review, then L06 (owner of `kernel/core/printk.c`, `kernel/core/panic.c`, `kernel/core/main.c`).
Nothing in this document has been run in QEMU. Host tests come first; anything not run in QEMU will be labeled as such.

## 1. Goals and non-goals

- Every kernel message becomes a record with a sequence number, timestamp, level and subsystem, readable as JSONL (`cat`, `grep`, `less`, `jq` friendly), per `docs/ARCHITECTURE.md`.
- The write path is cheap, allocation-free, safe in interrupt and panic context, and never blocks.
- Console output stays human readable by default. JSONL on the console is opt in.
- Philosophy: everything is a file (`/dev/klog`, `/sys/klog/*`), no mandatory anything, nothing leaves the machine. Reading the log is not telemetry.
- Non-goals for v1: persistent on-disk log, userspace journal daemon (journalctl-like, a later task), per-CPU buffers, structured key/value payloads beyond `msg`.

## 2. Existing code this must fit

- `kernel/include/ax/log.h`: `ax_log(level, fmt, ...)`, `ax_panic(fmt, ...)`, levels `AX_LOG_ERR=0 .. AX_LOG_DEBUG=3`. Already used by other teams' host tests as a stub contract, so **signatures and level values must not change**.
- `kernel/core/panic.c`: `ax_log` formats straight to `printk` as `[LEVEL] text`. `ax_panic` prints and halts.
- `kernel/core/printk.c`: `printk`/`ax_vprintk`, a single global sink (`ax_log_set_sink`, no getter), default sink writes serial with CRLF. Formatter supports `%s %d %u %x %p %c %%` with `l`/`ll`.
- `kernel/core/main.c`: `serial_init(); printk(banner); bootcheck_run();`. No clock, no timer, no IDT yet (T006 is L04's).

## 3. Record schema (v1)

One JSON object per line, UTF-8, `\n` terminated, no embedded newlines.

```
{"v":1,"seq":42,"ts":1234567890,"lvl":"info","sub":"boot","cpu":0,"msg":"Axiovarn fb: 1280x800 bpp=32"}
```

| Field | Type | Meaning |
|---|---|---|
| `v` | int | Schema version. Always first. Readers ignore unknown fields. |
| `seq` | u64 | Monotonic, starts at 1, never reused. A gap in `seq` seen by a reader means records were overwritten before it read them. |
| `ts` | u64 | Nanoseconds since boot from the monotonic clock. `0` until a clock is registered (see 6.3). Records before the clock keep ordering via `seq`. |
| `lvl` | string | `err`, `warn`, `info`, `debug`, `err..debug` map to `AX_LOG_*` 0..3 (unchanged, L07 contract). `panic` is klog level 4, written only by `ax_panic`. Level numbers are not in the JSON on purpose, so new levels can be added without renumbering. |
| `sub` | string | Subsystem tag, `[a-z0-9_]{1,15}`. `core` if the caller gave none. Raw `printk` lines use `printk`. |
| `cpu` | int | CPU index that wrote the record. `0` until SMP exists. |
| `msg` | string | The formatted message, JSON-escaped (`\"`, `\\`, `\n`, `\t`, `\u00XX` for other control bytes, invalid UTF-8 bytes as `\u00XX`). Truncated to 127 bytes (`KLOG_MSG_MAX` 128 incl. NUL). When cut, the record carries `"trunc":true` right after `msg`. |

Human text view (what `dmesg` prints by default and what the console shows by default):
`[   1.234567] info  boot: Axiovarn fb: 1280x800 bpp=32` (seconds.microseconds, or `[    0.000000]` before the clock).

## 4. Levels

Unchanged `AX_LOG_ERR/WARN/INFO/DEBUG`. Two independent thresholds:

- **Store level** (what goes into the ring). Default `debug`, so nothing is lost.
- **Console level** (what is echoed to serial/framebuffer). Default `info`.

Both settable on the kernel command line (`klog.store=`, `klog.console=`) and at runtime via `/sys/klog/` (admin writable, always readable, never locked out).

## 5. Ring buffer

- Static, in `.bss`, no allocator dependency: `CONFIG_KLOG_BUF_KB`, default 64 KiB, power of two. (Kconfig entry belongs to L02's Makefile/Kconfig work; I will send the exact stanza.)
- Reconciled with W02's `kernel/log/klog_core.c` (agent/L14-W02): **fixed-size slots**, not variable-length records. Simpler, host-testable, bounded cost. Each slot is `struct klog_record {u64 seq; u64 ts_ns; u16 cpu; u8 level; char subsys[16]; char msg[128];}` (about 168 bytes). JSON is rendered on read by `klog_format_json`.
- Ring policy: overwrite the oldest slot when full, `dropped` (u64) counts overwritten records. `seq` never reused, starts at 1. A reader holding an overwritten `seq` gets `KLOG_E_OVERWRITTEN` and resyncs to `klog_ring_first_seq`.
- Concurrency: one lock, interrupts disabled while held (spinlock with irq save once IDT/SMP exist; before that it is a plain flag). Held only for the memcpy, never while formatting or doing console I/O. Formatting happens into a stack buffer first.
- Panic/NMI path (`klog_panic`): `trylock`, and on failure proceeds without the lock; a torn newest record is acceptable on the way to a halt. Never spins forever.
- Readers (kernel side) are cursor based: `klog_read(u64 *cursor, char *buf, size_t n, int fmt)` returns whole lines, advances the cursor to `seq+1`, and if the cursor is older than the oldest record it jumps forward and the reader sees the gap. No reader holds the lock across copy-out of more than one record.

## 6. Kernel API (new header `kernel/include/ax/klog.h`, new file `kernel/core/klog.c`)

```
void klog_init(void);                              /* before first message */
void klog_set_clock(u64 (*now_ns)(void));          /* register monotonic ns clock */
void klog_vwrite(int lvl, const char *sub, const char *fmt, va_list ap);
void klog_write(int lvl, const char *sub, const char *fmt, ...) AX_PRINTF(3, 4);
size_t klog_read(u64 *cursor, char *buf, size_t n, int fmt /* KLOG_JSON|KLOG_TEXT */);
void klog_set_console_level(int lvl);
void klog_panic_dump(void);                        /* lock-free text dump of the ring tail */
```

`ax_log(level, fmt, ...)` becomes `klog_vwrite(level, "core", fmt, ap)`. A convenience macro `#define AX_LOG_SUB "foo"` lets a unit tag itself without changing `ax_log`'s signature (v1: `ax_log` always uses `core`; subsystem tagging uses `klog_write` directly).

### 6.1 Formatting without touching printk.c

`ax_vprintk` writes through one global sink, which is not reentrant and not safe to swap per call. I need a formatter that writes into a buffer. Two options for L06:

- **Option A (recommended for v1, zero edits to L06 files):** I add `kernel/core/klog_fmt.c` with a ~70 line `ax_vsnprintk` that supports the same specifiers as the documented contract (`%s %d %u %x %p %c %%`, `l`, `ll`, and `%lu %lx %llu %llx` already covered). Duplicates ~60 lines of printk.c. A host test compares both formatters on the same inputs so they cannot drift.
- **Formatter rules as implemented (`kernel/log/klog_fmt.c`)**: `%[flags # 0 -][width][l|ll|z]conv`, conv `d i u x X o c s p %`. `#` gives `0x`/`0X` for non-zero x/X and a leading `0` for o; zero prints plain `0`; ignored elsewhere. Anything unrecognised (other flags, `.`, `*`, `h`, `j`, `t`, unknown conversion, a spec cut off by the end of the string) is printed literally and consumes no argument; it is never guessed. A caller that passes an argument for an unsupported spec still shifts later arguments, so use only the listed specs. Tested against libc `snprintf` as an oracle (tests/klog/fmt_test.c).
- **Option B (cleaner long term):** L06 refactors `printk.c` so `puts_s`/`put_u` take a writer context and exports `ax_vsnprintk`; I delete my copy. Small, but it is their file and their call.

### 6.2 Console output and recursion

Today `printk` goes straight to the serial sink. To capture raw `printk` lines (bootcheck and others still call it) without editing `printk.c`:

- klog installs a tee through the existing `ax_log_set_sink()`: `klog_tee_sink(c)` forwards `c` to serial (same CRLF logic) and appends it to a line accumulator; on `\n` it commits one record `lvl=info, sub="printk"`.
- `klog_vwrite` echoes to the console by calling the serial writer directly and sets an `in_emit` flag so the tee ignores its own output (no double records, no recursion).
- Console format is text by default, JSONL if `klog.console_fmt=jsonl`.

### 6.3 Clock

No timer exists yet. `klog_set_clock()` is called by whoever lands the first monotonic source (L04, T006). Until then `ts=0`. Using `ax_time_now()` is wrong here: it is wall-clock seconds, 0 without an RTC, and can step.

## 7. dmesg interface

Reconciled with W03 (`kernel/log/dmesg.c`, agent/L14-W03, host-tested only). Read rules:
- Per-reader cursor `{next_seq, dropped}`. `open(since_seq)` clamps to the oldest record (clamping is not counted as dropped).
- One whole line per read, never partial. User buffer smaller than one line: error (`-ERANGE` in-kernel, `EINVAL` at the syscall), cursor not advanced. Minimum buffer 512 bytes.
- Level filter is a maximum level (`err` most severe, shows that level and more severe).
- `dmesg` flags: `-r`/`-j` JSONL, default text, `-l LEVEL`, `-s SEQ`, `-w`, `-c`, `-n N` (writes `/sys/klog/level_console`), exit codes 0/1/2. Detail in W03's `docs/dmesg-design.md`.

Kernel exposes files, userspace tools are thin:

| Path | Mode | Meaning |
|---|---|---|
| `/dev/klog` | read, poll | JSONL stream from a per-open cursor (starts at oldest record). `lseek(fd, seq, SEEK_SET)` positions by seq. `O_NONBLOCK` returns EAGAIN at the end; blocking read waits for new records. Always world readable unless the owner sets `/sys/klog/restrict`. |
| `/sys/klog/level_store`, `level_console` | r/w | Thresholds (4). |
| `/sys/klog/size`, `dropped`, `next_seq` | r | Buffer size, drop counter, next sequence. |
| `/sys/klog/clear` | w | Writing `1` advances the base so older records are discarded (admin). `seq` does not reset. |
| `/sys/klog/restrict` | r/w | Default `0` (anyone may read). Owner may set `1`. Axiovarn does not ship it locked down by default (philosophy: no artificial restriction on the owner). |

`dmesg` (userspace, MIT, in `tools/` or `userspace/`): default human text, `-j` raw JSONL, `-l LEVEL`, `-w` follow, `-s SEQ`, `-c` clear. It is just `/dev/klog` plus a formatter; `cat /dev/klog | grep` must work too.

These paths need devfs/sysfs, which depend on T009 (L07, VFS). **Until that lands**, the dmesg surface is `klog_read` plus a debug hook (see H6). The file layout above is the contract the VFS side implements; I will hand L14 a note for L07's team through L14.

## 7a. Decisions reconciling W02, W03, W01

1. Ring storage: W02's fixed slots win (msg 127 bytes, subsys 15, seq starts at 1). Section 5's variable-length layout is withdrawn.
2. Locking: `klog_core` stays lock-free, callers serialize. The single irq-safe lock lives in the glue (`klog.c`), around `klog_ring_push` and `klog_ring_read` copy-out.
3. L14 decision: JSON has `"v":1` first, `"trunc":true` after `msg` when cut (slot flag bit), and `panic` level (klog level 4, only from `ax_panic`). W02 adds these. Console text stays `[ERR] msg`. dmesg plain format is W03's `[ts] <level> msg`.
4. Reader API for dmesg: `klog_ring_first_seq`, `klog_ring_next_seq`, `klog_ring_read` (copy out by seq), `klog_format_json`, `klog_level_name`. `klog_read(cursor,...)` in section 6 becomes a thin wrapper over these.

## 8. Hook-point proposal for L06 (the only edits outside new files)

I will add new files only: `kernel/include/ax/klog.h`, `kernel/log/klog.c`, `kernel/log/klog_fmt.c`, tests, and a `Makefile.inc` line. The following changes in files L06 owns are **proposed, not made**. I will not touch them until L06 agrees in writing.

| # | File | Change | Lines |
|---|---|---|---|
| H1 | `kernel/core/main.c` | `klog_init();` immediately after `serial_init();`, before the banner. | +1 |
| H2 | `kernel/core/panic.c` | `ax_log` body replaced by `va_start; klog_vwrite(level, "core", fmt, ap); va_end`. Same signature, same level validation. Output text format on console stays `[LEVEL] text` unless console format is changed. | ~-8 / +4 |
| H3 | `kernel/core/panic.c` | In `ax_panic`, after `cli`: `klog_panic_dump()` after the panic message so the last N records reach serial even if the console level hid them. | +1 |
| H4 | `kernel/core/printk.c` | none for v1 (tee via existing `ax_log_set_sink`). Only if L06 picks Option B in 6.1. | 0 or refactor |
| H5 | `kernel/core/main.c` | After the first monotonic clock exists (L04): `klog_set_clock(...)`. Not part of this change; listed so the owner knows where it goes. | +1 later |
| H6 | `kernel/core/main.c` (optional, debug only) | Under `CONFIG_KLOG_DEBUG`, dump the ring as JSONL to serial at end of `kmain` so a QEMU serial test can assert on it. | +3 |

Behavior questions for L06:
1. Is it acceptable that `ax_log` text lines on the console keep `[ERR]` style while the ring holds the structured record? (Existing boot tests grep serial; I do not want to break T004's harness.)
2. Does L06 prefer Option A or B in 6.1?
3. Is `kernel/core/klog*.c` the right place, or should it live in `kernel/log/` per the layout ruling (`DECISIONS.md` 2026-11-28)?

## 9. Test plan

Host tests first (`tests/klog/`, MIT SPDX, compiled with host gcc against `klog.c`/`klog_fmt.c`, stubbing serial):

1. Schema: every emitted line parses as JSON (checked by a small strict parser in the test, and by `jq` when installed).
2. Escaping: quotes, backslash, newline, control bytes, non-UTF-8 bytes, message longer than 127 bytes (`trunc:true`).
3. Ring wrap: write more than the buffer, `seq` contiguous at the tail, `dropped` correct, gap visible to a slow reader.
4. Cursor reads: partial buffer sizes, resume mid-stream, cursor older than oldest.
5. Formatter parity: `ax_vsnprintk` vs `ax_vprintk` on a table of inputs.
6. Level thresholds for store and console.
7. Reentrancy: tee does not double-record klog's own console output.
8. Panic path with the lock held.

QEMU (`-display none`, serial capture, via T004's harness once merged) comes second and will be labeled separately: boot banner appears as a record, `ax_log` output unchanged on serial, no triple fault.

## 10. Open items

- Kconfig stanza for `CONFIG_KLOG_BUF_KB` (L02).
- devfs/sysfs surface (L07).
- Monotonic clock (L04).
- Userspace `dmesg` and, later, a journal daemon that persists `/dev/klog` to disk (separate task).
- Whether the ring should be preserved across warm reboot for crash analysis (later, needs a reserved memory region, L05/L04).

## 11. Final hook answers (L06 agreed, relayed by L14)

H1-H6 yes, Option A, location `kernel/log/`. Conditions: `ax_log` signature unchanged (body only) with a fallback to the default sink while klog is uninitialised; banner stays the first line; `klog_panic_dump` is bounded, lock-free, no allocation, no recursion, after the existing panic text; tee chains to the previous sink (needs `ax_log_get_sink()`, one small addition to printk.c/printk.h, because L03's `ax_console_log_attach` uses the same single slot and must chain too); `klog_set_clock` only when L04's ns clock is on main; `CONFIG_KLOG_DEBUG` default off, JSONL dump before `bootcheck_finish`, no `AXV-TEST` at column 0 inside JSON lines. Hook edits go on a branch `agent/L14-W01-hooks` for L06 to merge via `agent/L06-W06-int`.
