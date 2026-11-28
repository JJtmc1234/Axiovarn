<!-- SPDX-License-Identifier: GPL-3.0-only -->
# dmesg: kernel read API and userspace tool, design v1

Task T011. Author L14-W03. Companion to L14-W01's `docs/klog-design.md` (schema, ring, files)
and L14-W02's `kernel/log/klog_core.c` (ring and JSON formatter). Status: DRAFT.
Verification: the kernel read API (`kernel/log/dmesg.c`) is host-tested only
(`sh tests/host/dmesg/run.sh`, ASan+UBSan). **Nothing here has run in QEMU.** The userspace tool
and the `/dev/klog` file are design only; they wait on T009 (VFS) and the syscall layer.

## 1. Kernel read API (implemented, host-tested)

`kernel/include/ax/dmesg.h`. Reader state is a per-reader cursor; the ring is never consumed.

```
struct ax_dmesg_cursor { u64 next_seq; u64 dropped; };
void ax_dmesg_open(c, ring, since_seq);
long ax_dmesg_read(c, ring, max_level, fmt, buf, cap);   /* fmt: AX_DMESG_PLAIN | AX_DMESG_JSONL */
```

Rules (each covered by `tests/host/dmesg/test_dmesg.c`):

| Case | Behavior |
|---|---|
| `since_seq` 0 or older than oldest held | start at the oldest record; not counted as dropped |
| reader fell behind the ring | `dropped += lost`, resume at oldest held record |
| nothing new | returns 0, cursor kept, a later call sees new records |
| level filter | records with level > `max_level` are skipped (err = 0 is most severe); `KLOG_PANIC` (numbered 4) is the most severe and is never filtered out |
| one record per call | one whole line ending in `\n`, never partial |
| `cap` too small | `-AX_ERANGE`, `buf[0]=0`, cursor not advanced |
| bad args | `-AX_EINVAL` |
| locking | none inside; caller holds the log lock across the call. Never blocks. |

Plain format: `[   12.345678] <warn> sub: message` (L14 ruled this stands; console text stays `[ERR] msg`).

Not yet decided (needs L06 via L14): the global ring instance and the lock that guards it. This
API takes the ring as a parameter so it does not care.

**Level ordering trap.** `KLOG_PANIC` is 4, numerically above `KLOG_DEBUG` (3), yet it is the most
severe level. Any filter written as `level <= max_level` silently hides panic records. Treat panic
as severity 0 (above err) in every filter: `ax_dmesg_read` special-cases it, `jfmt` stores it as 4
and callers must do the same, and a regression test covers it
(`tests/host/dmesg/test_dmesg.c`, "panic records are never filtered out"). W01's glue
(`/sys/klog/level_store`, `level_console`) must do the same: a console level of `err` still
shows panic.

## 2. `/dev/klog` semantics (contract for the VFS side)

Implemented later on top of section 1, one cursor per open file description:

- `read(2)`: returns whole lines only, as many as fit. `EINVAL` if the user buffer is smaller than
  one line (minimum 512 bytes, matching the line maximum). `EAGAIN` at the end with `O_NONBLOCK`;
  otherwise blocks until a new record. A reader that fell behind gets a normal line stream: the
  `seq` gap is the signal. The `dropped` count is exposed through `/sys/klog/dropped`.
- `lseek(fd, seq, SEEK_SET)`: same as `ax_dmesg_open`. `SEEK_END` positions at `next_seq`
  (tail), `SEEK_SET 0` at the oldest record.
- `poll`: readable when `cursor.next_seq < next_seq`.
- Output is JSONL. The level filter is applied by the tool, not the file, so `cat /dev/klog`
  shows everything.

## 3. Userspace `dmesg` tool (design)

License MIT, source `userspace/dmesg/dmesg.c`, built against the musl port (T010). Only
`open/read/lseek/write/poll`, no other dependencies. Default is human text; the tool is a thin
formatter, and `cat /dev/klog | grep` must keep working without it.

```
dmesg [-j] [-l LEVEL] [-s SEQ] [-w] [-c] [-n LEVEL] [-H] [-h]
```

| Flag | Meaning |
|---|---|
| (none) | print all records as text, then exit |
| `-j`, `--json` | raw JSONL passthrough |
| `-l`, `--level LEVEL` | show LEVEL and more severe (`err`,`warn`,`info`,`debug`, or 0-3) |
| `-s`, `--since SEQ` | start at record SEQ (clamped to oldest) |
| `-w`, `--follow` | after printing, keep waiting for new records (`poll`) |
| `-c`, `--clear` | after printing, write `1` to `/sys/klog/clear` |
| `-n`, `--console-level LEVEL` | write `/sys/klog/level_console` and exit |
| `-H`, `--no-header` | omit the timestamp column in text mode |

Exit codes: 0 ok, 1 runtime error (open/read/write failure, message to stderr), 2 usage.

Behavior details:
- Parsing JSONL back to text: the tool uses a minimal strict parser for the fixed schema
  (`v`, `seq`, `ts`, `lvl`, `sub`, `cpu`, `msg`, optional `trunc`). Unknown fields are ignored
  (W01: readers ignore unknown fields). A line that fails to parse is printed verbatim to stderr
  with a note and skipped; it never aborts the run.
- Gaps: if `seq` jumps forward by N in text mode, print `[dmesg: N records lost]` before the line.
- Output is flushed per line when `-w` is used, so pipes are responsive.
- `-j -l LEVEL` filters on `lvl` without re-serializing (the original line is passed through).
- No network, no config files, no telemetry; reading the log is not telemetry.

Test plan, in order: (1) host: feed canned JSONL (including escapes, `trunc`, gaps, garbage lines)
to the formatter built for the host, compare to golden text; (2) host: flag parsing table;
(3) QEMU, after T009/T010 land and labeled as such: `dmesg | grep` in the first shell.

## 4. Open items

- Settled by W01 (section 7a of klog-design.md): W02's fixed slots, seq from 1, lock in W01's glue
  `klog.c`, `"v":1` first (W02 to add), no `trunc`/`panic` in v1. dmesg.c already uses exactly the
  agreed functions; no change needed. Once W02 adds `v`, rerun the host test.
- Global ring and lock location (L06, via L14).
- `/dev/klog` and `/sys/klog/*` implementation (L07, T009).

## 5. Userspace formatter (implemented, host-tested)

`userspace/dmesg/jfmt.[ch]` (MIT) parses one JSONL line and renders text; tested by
`sh tests/host/dmesg-tool/run.sh` (ASan+UBSan, host only, not QEMU): escapes, unknown fields,
`trunc`, `panic`, malformed and overflowing input. The `dmesg` main (flags, `/dev/klog` I/O) is
not written yet; it waits on T009/T010.
