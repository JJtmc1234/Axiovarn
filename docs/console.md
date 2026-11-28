<!-- SPDX-License-Identifier: MIT -->
# Console interface spec (T007)

Owner: L03 team. Author of this document: L03-W14. Written against the merged tree on agent/L03-W14 (agent/L03 merged in). Sections cite files, not commits; if code and this document disagree, the code wins and this document is a bug.

Status legend:
- **verified** = run in a booted kernel under QEMU.
- **host tested only** = built and run on the dev host (`sh kernel/console/tests/run-host.sh`, 23 suites, 0 problems at the time of writing), never in a booted kernel.
- **compile-checked only** = compiled, not even run on the host.

**Nothing in the console has been verified in a booted kernel.** Every unit below is host tested only unless a section says otherwise. In particular `ax_console_boot_init()` and `ax_console_start()` exist but are not called from `kmain` yet (L06 owns `kmain`), so no kernel build runs the console.

## Layout and build
Sources in `kernel/console/`, public headers in `kernel/include/ax/`, host tests in `kernel/console/tests/` (framework `axtest.h`, runner `run-host.sh`, markers per docs/DECISIONS.md). `kernel/console/Makefile.inc` (W13) decides which files are built, by name:

| Pattern | Option |
|---|---|
| `serial_*.c` | `CONFIG_CONSOLE_SERIAL` |
| `fb_*.c`, `font*.c`, `term_*.c`, `kbd_*.c` | `CONFIG_CONSOLE_FB` (`fb.c` is always built) |
| `kbd_irq.c`, `serial_irq.c` | `CONFIG_CONSOLE_IRQ` in addition to the serial/fb gate (default n; needs `ax/irq.h`) |
| `shell*.c` | `CONFIG_CONSOLE_SHELL` |
| `selftest/*_suite.c` | `CONFIG_CONSOLE_SELFTEST` (needs serial and shell; default n) |
| `tests/` | never part of the kernel |
| everything else (`console.c`, `inring.c`, `utf8.c`, `vtparse.c`, `ldisc/*.c`, `console_boot.c`, `console_start.c`, `console_log.c`) | always |

Kconfig options are in `kernel/console/Kconfig`; serial, fb and shell default to y, the selftest and `CONSOLE_IRQ` default to n.

## Data flow
Output: callers use `ax_console_write()` (or the log hook), which hands raw bytes to every registered sink. The serial sink translates LF to CRLF and sends bytes out. The framebuffer sink runs bytes through the VT parser, then the UTF-8 decoder, into the terminal cell grid, which the font renderer draws on the framebuffer.

Input: serial RX and the PS/2 keyboard each fill their own byte ring (`ax_conin_put`). `ax_console_read()` drains the rings. The line discipline edits lines from those bytes and echoes through the console. The debug shell reads lines from the line discipline.

## Console core (W01; console.h, console.c, host tested only)
- Sinks: `struct ax_console_sink { name, flags, write, flush, read_byte, priv, registered }`. `name` and `write` are required. Flags `AX_CSINK_SERIAL`, `AX_CSINK_FB`, `AX_CSINK_EARLY` (usable before init finished, polling-safe). The struct must outlive its registration. At most `AX_CONSOLE_MAX_SINKS` (8).
- Registry: `ax_console_init()`, `ax_console_register()`, `ax_console_unregister()`, `ax_console_sink_count()`. Codes `AX_CON_OK 0`, `EINVAL -1`, `EFULL -2`, `EEXIST -3`, `ENOENT -4`, `EAGAIN -5`.
- Output: `ax_console_write(buf,len)`, `ax_console_puts()` (no implicit newline), `ax_console_flush()`. Bytes are raw; each sink translates for itself. A UTF-8 sequence can be split across two writes, so framebuffer-side decoder state must persist between calls (it does, see Terminal).
- Panic path: `ax_console_emergency_write(s,n)` is lock-free, skips flush, writes nothing before init. It can interleave with a half-decoded sequence; the decoder then resynchronizes and a stray U+FFFD may result.
- Input API: `ax_console_input_push(src, buf, len)` pushes into the ring of a source (`AX_CONIN_SERIAL` or `AX_CONIN_KBD`); `ax_console_read(buf,len,flags)` with `AX_CREAD_NONBLOCK` (returns `AX_CON_EAGAIN` when empty, otherwise blocks through the ring's hooks); `ax_console_input_avail()`; `ax_console_poll()` polls every sink's `read_byte` (at most `AX_CONSOLE_POLL_MAX` 256 bytes per sink per call) into the ring implied by the sink's flags. Single-producer rule: per source use either `read_byte` polling or direct pushes, never both.
- Log glue: `ax_console_log_attach()` (`console_log.c`) installs a character sink with L06's `ax_log_set_sink()` (`ax/printk.h`) so log output reaches the console.
- Locking: v0 is single CPU.

## Input rings (W09; inring.h, inring.c, host tested only)
- `struct ax_ring`: lock-free SPSC byte ring, `AX_RING_SIZE` 256, **drop-newest** on overflow (`ax_ring_drops()` counts losses).
- Console input: one ring per source (`AX_CONIN_SERIAL`, `AX_CONIN_KBD`) so each stays single-producer. `ax_conin_put/read/avail/drops`. Reads drain sources round-robin. Exactly one consumer context at a time.
- Blocking: `ax_conin_read_blocking()` spin-polls until the scheduler (T008) installs `ax_conin_set_hooks({wait, wake})`. The header documents the lost-wakeup rule `wait()` must obey. Install hooks before enabling source IRQs.

## Serial backend (W02; serial_*.c, host tested only)
- `ax_serial_console_init()` registers sink `serial0` (`AX_CSINK_SERIAL | AX_CSINK_EARLY`).
- TX: `\n` becomes `\r\n`, an existing `\r\n` is not doubled (state kept across calls). Bytes pass through otherwise, so UTF-8 reaches the host terminal unchanged.
- RX: the sink's `read_byte` is **NULL on purpose**. `ax_serial_console_rx_service()` (`serial_rx.c`) drains the UART into `ax_conin_put(AX_CONIN_SERIAL, ...)`; it must have exactly one caller context (poll loop or ISR). CR from the terminal becomes `\n`, an LF right after a CR is swallowed.
- Hardware: `serial_rx_hw.c` provides `ax_ser_putc` (L06's `serial_putc`), `ax_ser_getc_nb` (COM1 line status data-ready bit, error bits cleared) and `ax_ser_rx_irq_enable` (IER bit 0). L06's init leaves IER=0, so RX is pure polling until the IRQ is enabled. Real port I/O is untested outside the host.
- IRQ: `serial_irq.c` hooks COM1 (ISA IRQ 4) through `ax/irq.h`. **Gated off** by `CONFIG_CONSOLE_IRQ` (default n): `ax/irq.h` does not exist in this tree, and the code has never run.

## Framebuffer driver (W03; fb.h, fb.c, host tested only)
32 bpp linear framebuffers described by channel size and shift (Limine fields map 1:1). `ax_fb_init` validates (`AX_FB_EINVAL`, `AX_FB_EUNSUPP` for other than 32 bpp) without touching pixels. Colors are logical `0x00RRGGBB`, packed internally (`ax_fb_pack/unpack`). Drawing: `putpixel`, `getpixel`, `fill_rect`, `clear`, `xor_rect` (cursor), `blit`, `scroll_up`; everything is clipped. Allocation-free and lock-free, so panic-safe. The boot code must guarantee the memory is mapped.

## Font (W04; font.h, font8x16.c, font.c, host tested only)
8x16 bitmap font, **Latin-1 only** (256 glyphs, indexed by code point). Code points above 0xFF are drawn as `?`; this includes U+FFFD, so invalid UTF-8 currently appears as `?`, not as a replacement glyph. `ax_font_glyph`, `ax_font_draw` (pixel callback), `ax_font_draw32` (fast path). License: ter-116n 8x16 bitmap font data by Dimitar Toshkov Zhekov, converted to a C table, SIL OFL 1.1, an excepted third-party component under the GPL-3.0-only kernel (`font8x16.c` carries `SPDX-License-Identifier: OFL-1.1`; the original files `font.c` and `font.h` are GPL-3.0-only). The upstream font declares a Reserved Font Name, so we do not present our data under that name or claim it is that font; we call it "ter-116n data" and keep the upstream attribution. `OFL.txt` must stay next to `font8x16.c`. Exact wording, source checksum and compliance notes are in `kernel/console/FONT-LICENSE.md` (owner W04). This is a project policy reading (docs/LICENSING.md: third-party files keep their upstream license), not legal review.

## Terminal (W05; term.h, term_cell.c, term_sink.c, fb_console.c, host tested only)
- `ax_term_t`: cell grid (code point, fg, bg), caller-supplied storage, 16-color palette, cursor, wrap-pending, tab width, save/restore cursor. Renders through `ax_term_ops_t` callbacks (`draw_cell`, optional `scroll_up`, optional `cursor`).
- Output: `ax_term_putc(cp)` handles `\n` (CR+LF), `\r`, `\b`, `\t`, ignores `\a`, drops other controls, wraps and scrolls. `ax_term_write` treats bytes as Latin-1. `ax_term_write_utf8` decodes with `ax/utf8.h` and keeps decoder state in the terminal across calls.
- Console sink (`ax_term_sink_init`, flags `AX_CSINK_FB`): bytes go through the VT parser first; printable and C0 bytes then go through the UTF-8 decoder into `ax_term_putc`. Order is parser, then decoder.
- Framebuffer console (`ax_fbcon_init`, `ax_fbcon_init_clamped`, sink `fb0` via `ax_fbcon_sink`): binds terminal, font and fb. Cell is 8x16, cursor is an XOR rectangle. Grid size is `width/8 x height/16`; leftovers stay untouched.
- Not handled: wide characters, combining marks, scrollback.

## UTF-8 decoder (W14; utf8.h, utf8.c, host tested only)
- Streaming, byte at a time: `ax_utf8_init`, `ax_utf8_feed(d, byte, out[2])` returns 0, 1 or 2 code points, `ax_utf8_flush(d, out[1])` for a truncated tail. No allocation; needs only `<stdint.h>`.
- Invalid input becomes U+FFFD, one per maximal invalid subpart. Rejected: overlong forms, surrogates, above U+10FFFF, bytes C0, C1, F5..FF, stray continuation bytes, truncated sequences. An invalid byte that interrupts a sequence is reprocessed as a new start byte (hence up to 2 outputs).
- Evidence: 21 cases in `tests/test_utf8.c`; W15 differential-fuzzed 200,000 random inputs against Python's utf-8 `replace` decoder with 0 mismatches. Host tested only.
- One code point is one cell. The terminal is the only user. The line discipline and serial do not use this decoder (see below).

## VT escape parser (W06; vtparse.h, vtparse.c, host tested only)
Byte-fed state machine, never allocates or fails; malformed sequences are discarded and counted (`ignored`). Supported: C0 controls, CSI cursor movement (`A B C D E F G d H f`), erase (`J K`), SGR (16, 256 and truecolor, plus bold/dim/italic/underline/blink/reverse/hidden/strike flags), save/restore cursor (`ESC 7/8`, `CSI s/u`), DEC private modes `h`/`l` (reported, not interpreted), `ESC c`. OSC/DCS/APC/PM/SOS strings are consumed and ignored. 8-bit C1 controls are not interpreted: bytes >= 0x80 go to `print()` so the UTF-8 layer works.

What the terminal does with the parser's callbacks (`term_sink.c`):
- SGR sets foreground and background only. Default maps to the terminal default, indexed 0-15 map directly, and 256-color indexes 16-255 and truecolor RGB are mapped to the nearest of the 16 palette entries (squared RGB distance). BOLD brightens the foreground (`fg |= 8`) when it is 0-7 and not RGB. REVERSE swaps foreground and background. DIM, ITALIC, UNDERLINE, BLINK, HIDDEN and STRIKE are parsed and then ignored: no visible effect.
- DEC private modes: only `?25` (cursor show/hide) is acted on; the rest are ignored.
- Erase display mode 3 is treated like mode 2. `ESC c` resets attributes, homes the cursor and clears the screen.

## PS/2 keyboard (W08; kbd.h, kbd_*.c, host tested only)
- Pipeline: i8042 bytes, `ax_kbd_decoder` (scan code set 1 or 2, set chosen from the controller's translation bit), position-based `enum ax_key`, `ax_kbd_translate` with modifiers and lock LEDs, bytes for the console. Table-driven keymaps; only `ax_keymap_us` exists, so input is ASCII-range only.
- Output encoding: Enter `\r`, Backspace 0x7f, Tab `\t`, Shift-Tab `ESC [ Z`, Alt+x `ESC x`, Ctrl+letter 0x01..0x1a, arrows/Home/End/Ins/Del/PgUp/PgDn/F1-F12 as xterm sequences with modifier parameters.
- Driver: `ax_i8042_init`, `ax_i8042_drain`, `ax_i8042_poll`, LED flush (`ax_i8042_leds_flush`, thread context only). Port I/O goes through `struct ax_i8042_io` (real x86 ports in `kbd_x86_io.c`; host tests substitute a fake).
- Console wiring (`kbd_conin.c`): `ax_i8042_pump` and `ax_kbd_poll` feed `AX_CONIN_KBD`. `ax_kbd_poll` returns 0 when an IRQ owns the controller.
- IRQ: `kbd_irq.c` (IRQ1, `ax_i8042_irq_enable`) is **gated off** by `CONFIG_CONSOLE_IRQ` (default n): `ax/irq.h` does not exist yet, compile-checked at best, never run. Once the IRQ owns the controller, LEDs are no longer updated.

## Line discipline (W07; ldisc.h, ldisc/ldisc.c, host tested only)
- API: `ax_ldisc_init(ld, echo_cb, ctx)`, `ax_ldisc_input(ld, byte)` returns `AX_LDISC_NONE`, `LINE`, `INTR` or `EOF`, `ax_ldisc_line(ld,&len)` (valid until the next input call), `ax_ldisc_text()`.
- Keys: CR/LF submit; 0x08 and 0x7f backspace; Ctrl-U, Ctrl-K, Ctrl-W kills; Ctrl-A/E, Ctrl-B/F movement; Ctrl-P/N history; Ctrl-C interrupt; Ctrl-D EOF on an empty line, delete-at-cursor otherwise; ANSI CSI/SS3 arrows, Home, End, Delete (modifiers ignored).
- Limits: 256 bytes per line (bytes, not characters; a multi-byte character that does not fit is rejected whole); 16 history lines, empty lines and consecutive duplicates skipped.
- Echo uses only printable bytes, BS, CR and LF. **Known limit:** a line longer than the terminal width breaks BS-based redraw, because BS cannot cross a wrap. Fine for serial in 0.0.2, a real problem on a framebuffer screen once lines wrap.
- The ldisc never prints a prompt (the shell loop does).
- UTF-8: no use of `ax/utf8.h`. It has its own small check, stores and echoes well-formed sequences unchanged and atomically, edits per character (one code point = one column, wide and combining characters drift), and silently drops malformed or interrupted sequences (no U+FFFD).

## Debug shell (W12; shell.h, shell*.c, host tested only)
- Core (`ax_shell_init`, `ax_shell_exec`, `ax_shell_parse`): commands `help`, `echo`, `clear`, `version`, and the uptime hook if the environment provides one. Quoting with `"..."`, `'...'` and backslash escapes. Returns the command status; 127 for an unknown command.
- Glue: `ax_shell_run` (prompt `axv> `, line source, Ctrl-C prints `^C` and a new prompt, EOF ends the loop), `ax_shell_ldisc_init` (adapts the line discipline), `ax_shell_console_env/getbyte/echo` (kernel build; bytes come from `ax_console_poll` and the console input rings, output goes to `ax_console_write`). `ax_shell_idle` is an optional hook called while waiting for input.

## Boot-time init order (W03, W11; console_boot.c, console_start.c, host tested only)
1. `kmain` (L06) calls `ax_console_boot_init(const struct ax_fb_info *fb)` after `serial_init()`. It runs `ax_console_init()`, registers `serial0` (if `CONFIG_CONSOLE_SERIAL`), then validates the framebuffer and registers `fb0` (if `CONFIG_CONSOLE_FB` and `fb != NULL`). Serial goes first so framebuffer failures are visible. All storage is static; a failed step is skipped, with a one-line notice on the other sinks if the framebuffer is unusable. The terminal grid is clamped to `AX_CONSOLE_BOOT_MAX_COLS x MAX_ROWS` (default 256 x 100, about 200 KB of `.bss`); on bigger screens it sits in the top-left corner.
2. Optionally `ax_console_log_attach()` to route log output to the console.
3. `kmain` then calls `ax_console_start()`, which never returns: initializes the i8042 keyboard (skipped if there is no controller), runs the in-kernel selftest if `CONFIG_CONSOLE_SELFTEST`, runs the shell on the line discipline if `CONFIG_CONSOLE_SHELL`, otherwise loops draining input. All input is polled (no `hlt`, since no timer or RX interrupt is wired).

**Neither call is made from `kmain` yet.** Until L06 adds them, the console is not part of any boot.

## In-kernel selftest (W11; selftest/console_suite.c, compile-checked only)
`ax_console_suite_run()` prints AXV-TEST markers (suite `console`) through the console, using temporary capture sinks. Built only with `CONFIG_CONSOLE_SELFTEST`. It has never run in a booted kernel, so there are no verified results. An expect-style QEMU driver script is W11's, in `tests/serial/` at the repo root; read that script for what it actually checks before quoting it.

## Verification status
| Unit | Status |
|---|---|
| console core, rings, log glue | host tested only |
| serial backend (TX, RX service, hardware glue) | host tested only; real UART access never run |
| serial IRQ, keyboard IRQ | gated off (no `ax/irq.h`), never run |
| framebuffer driver, font, terminal, fb console | host tested only; no real framebuffer ever drawn to |
| VT parser, UTF-8 decoder, line discipline | host tested only |
| PS/2 keyboard | host tested only against a fake controller |
| shell | host tested only |
| boot init and start | host tested only; not called from `kmain` |
| in-kernel selftest | compile-checked only |
| anything in a booted kernel | none |

## Known gaps
- U+FFFD and any code point above 0xFF draw as `?` (Latin-1 font).
- Line editing breaks when an edited line wraps past the terminal width.
- No keymap other than US; no non-ASCII keyboard input.
- No IRQ-driven input; polling only.
- No wide or combining character support anywhere.
