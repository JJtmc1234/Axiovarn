#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axmenuconfig: curses menu UI for the Prometheus Kconfig subset.

Usage: axmenuconfig.py [--config .config] [--kconfig Kconfig] [--list]

Python 3 standard library only. The parser/evaluator is scripts/axconfig.py
(owner L02-W03); this file only presents and edits through its public API:
  Config(parse(kconfig)), cfg.load(), cfg.entries(), cfg.set(), cfg.modified,
  cfg.write(), axconfig.ConfigError.

Keys: Up/Down j/k move, PgUp/PgDn page, Enter/Right open a menu or edit a value,
Left/Esc go back, Space toggles a bool, y/n set a bool, ? shows help,
s saves, q quits (asks save/discard/cancel when there are unsaved changes).

No tty on stdin or stdout (or --list): prints the visible options read-only,
never prompts, never writes, exits 0.
Exit codes: 0 ok (saved, discarded or list mode), 1 error (message on stderr), 2 bad usage.
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def eprint(*a):
    print("axmenuconfig:", *a, file=sys.stderr)


def unq(raw):
    if raw is not None and len(raw) >= 2 and raw[0] == raw[-1] == '"':
        return raw[1:-1]
    return raw


def view(entries, path):
    """Entries directly inside the menu named by `path` (list of titles; [] = top level).
    Returns None if the menu no longer exists (e.g. its dependency was switched off).
    Menus with nothing visible inside are left out."""
    lo, hi, depth = 0, len(entries), 0
    for title in path:
        i = lo
        while i < hi and not (entries[i].kind == "menu" and entries[i].depth == depth
                              and entries[i].title == title):
            i += 1
        if i >= hi:
            return None
        j = i + 1
        while j < hi and entries[j].depth > depth:
            j += 1
        lo, hi, depth = i + 1, j, depth + 1
    out = []
    i = lo
    while i < hi:
        e = entries[i]
        if e.depth != depth:
            i += 1
            continue
        if e.kind == "menu":
            j = i + 1
            while j < hi and entries[j].depth > depth:
                j += 1
            if any(x.kind in ("symbol", "comment") for x in entries[i + 1:j]):
                out.append(e)
            i = j
        else:
            out.append(e)
            i += 1
    return out


def fmt_value(e):
    if e.type == "bool":
        return "[*]" if e.value == "y" else "[ ]"
    return "(%s)" % unq(e.raw)


def item_label(e):
    if e.kind == "comment":
        return "*** %s ***" % e.title
    if e.kind == "menu":
        return "%s  --->" % e.title
    ro = " (forced by select)" if e.selected else ""
    return "%s %s%s" % (fmt_value(e), e.prompt or e.name, ro)


# ---------------------------------------------------------------- list mode
def list_mode(cfg, out=None):
    out = out or sys.stdout
    es = cfg.entries()

    def walk(path):
        items = view(es, path)
        pad = "  " * len(path)
        for e in items or []:
            if e.kind == "menu":
                print("%s== %s ==" % (pad, e.title), file=out)
                walk(path + [e.title])
            elif e.kind == "comment":
                print("%s# %s" % (pad, e.title), file=out)
            else:
                v = e.value if e.type == "bool" else e.raw
                if e.type == "string":
                    v = '"%s"' % unq(e.raw)
                print("%sCONFIG_%s=%s    %s" % (pad, e.name, v, e.prompt or ""), file=out)

    walk([])


# --------------------------------------------------------------- editing
def apply_edit(cfg, e, key):
    """Edit one symbol entry. key: 'toggle' (bool) or ('text', str) (int/hex/string).
    Returns an error/notice string, or None on success. Used by the UI and the tests."""
    import axconfig
    if e.selected or not e.editable:
        return "%s is forced on by a select" % e.name
    try:
        if e.type == "bool" and key == "toggle":
            cfg.set(e.name, e.value != "y")
        elif isinstance(key, tuple) and key[0] == "text" and e.type in ("int", "hex", "string"):
            cfg.set(e.name, key[1] if e.type == "string" else key[1].strip())
        else:
            return "unsupported edit"
    except axconfig.ConfigError as ex:
        return str(ex)
    return None


# ------------------------------------------------------------------ curses
def run_curses(cfg, config_path):
    import curses
    import axconfig

    def ui(scr):
        try:
            curses.curs_set(0)
        except curses.error:
            pass
        try:
            curses.use_default_colors()
        except curses.error:
            pass
        path, sel, top, msg = [], 0, 0, ""
        saved = {}   # menu path -> (sel, top) memory

        def prompt(text, initial=""):
            h, w = scr.getmaxyx()
            buf = list(initial)
            try:
                curses.curs_set(1)
            except curses.error:
                pass
            try:
                while True:
                    scr.move(h - 1, 0)
                    scr.clrtoeol()
                    scr.addnstr(h - 1, 0, text + "".join(buf), w - 1)
                    k = scr.getch()
                    if k in (10, 13, curses.KEY_ENTER):
                        return "".join(buf)
                    if k == 27:
                        return None
                    if k in (curses.KEY_BACKSPACE, 127, 8):
                        if buf:
                            buf.pop()
                    elif 32 <= k < 127:
                        buf.append(chr(k))
            finally:
                try:
                    curses.curs_set(0)
                except curses.error:
                    pass

        def show_text(title, body):
            scr.erase()
            h, w = scr.getmaxyx()
            scr.addnstr(0, 0, title, w - 1, curses.A_BOLD)
            for i, ln in enumerate((body or "(no help text)").splitlines()[: h - 3]):
                scr.addnstr(2 + i, 0, ln, w - 1)
            scr.addnstr(h - 1, 0, "press any key", w - 1)
            scr.getch()

        def save():
            try:
                cfg.write(config_path)
                return "saved %s" % config_path
            except (axconfig.ConfigError, OSError) as ex:
                return "SAVE FAILED: %s" % ex

        while True:
            items = view(cfg.entries(), path)
            while items is None and path:      # menu vanished
                path.pop()
                items = view(cfg.entries(), path)
            sel = max(0, min(sel, len(items) - 1))
            h, w = scr.getmaxyx()
            rows = max(1, h - 4)
            top = min(top, sel)
            if sel >= top + rows:
                top = sel - rows + 1
            scr.erase()
            title = " > ".join([cfg.kc.mainmenu] + path)
            scr.addnstr(0, 0, title + ("  [modified]" if cfg.modified else ""), w - 1, curses.A_BOLD)
            for i, e in enumerate(items[top: top + rows]):
                scr.addnstr(2 + i, 0, item_label(e), w - 1,
                            curses.A_REVERSE if top + i == sel else 0)
            scr.addnstr(h - 2, 0, "Up/Down move  Enter open/edit  Space/y/n bool  ? help  s save  q quit", w - 1)
            scr.addnstr(h - 1, 0, msg, w - 1)
            msg = ""
            scr.refresh()
            k = scr.getch()
            cur = items[sel] if items else None
            if k in (curses.KEY_UP, ord("k")):
                sel -= 1
            elif k in (curses.KEY_DOWN, ord("j")):
                sel += 1
            elif k == curses.KEY_PPAGE:
                sel -= rows
            elif k == curses.KEY_NPAGE:
                sel += rows
            elif k in (curses.KEY_LEFT, 27) and path:
                saved[tuple(path)] = (sel, top)
                path.pop()
                sel, top = saved.get(tuple(path), (0, 0))
            elif k in (10, 13, curses.KEY_ENTER, curses.KEY_RIGHT) and cur is not None:
                if cur.kind == "menu":
                    saved[tuple(path)] = (sel, top)
                    path.append(cur.title)
                    sel, top = 0, 0
                elif cur.kind == "symbol":
                    if cur.type == "bool":
                        msg = apply_edit(cfg, cur, "toggle") or ""
                    elif not cur.editable:
                        msg = "%s is forced by a select" % cur.name
                    else:
                        txt = prompt("%s = " % cur.name, unq(cur.raw))
                        if txt is not None:
                            msg = apply_edit(cfg, cur, ("text", txt)) or ""
            elif k in (ord(" "), ord("y"), ord("n")) and cur is not None \
                    and cur.kind == "symbol" and cur.type == "bool":
                want = {ord("y"): "y", ord("n"): "n"}.get(k, "n" if cur.value == "y" else "y")
                if want != cur.value:
                    msg = apply_edit(cfg, cur, "toggle") or ""
            elif k == ord("?") and cur is not None and cur.kind == "symbol":
                show_text("CONFIG_%s" % cur.name, cur.help)
            elif k == ord("s"):
                msg = save()
            elif k == ord("q"):
                if not cfg.modified:
                    return "no changes"
                scr.move(h - 1, 0)
                scr.clrtoeol()
                scr.addnstr(h - 1, 0, "Unsaved changes. s=save d=discard c=cancel: ", w - 1)
                kk = scr.getch()
                ans = chr(kk).lower() if 32 <= kk < 127 else ""
                if ans.startswith("s"):
                    msg = save()
                    if not cfg.modified:
                        return msg
                elif ans.startswith("d"):
                    return "discarded changes"

    return curses.wrapper(ui)


def parse_args(argv):
    p = argparse.ArgumentParser(prog="axmenuconfig.py", description=__doc__.split("\n")[0])
    p.add_argument("--config", default=".config", help="config file to read and write (default .config)")
    p.add_argument("--kconfig", default="Kconfig", help="root Kconfig (default ./Kconfig)")
    p.add_argument("--list", action="store_true", help="plain list mode, no UI, no writes")
    return p.parse_args(argv)


def main(argv=None):
    args = parse_args(sys.argv[1:] if argv is None else argv)
    sys.path.insert(0, HERE)
    try:
        import axconfig
    except ImportError as e:
        eprint("cannot import scripts/axconfig.py (owner L02-W03): %s" % e)
        return 1
    try:
        cfg = axconfig.Config(axconfig.parse(args.kconfig))
        if os.path.exists(args.config):
            cfg.load(args.config)
        else:
            eprint("%s not found, starting from Kconfig defaults" % args.config)
        for w in list(cfg.warnings) + list(cfg.kc.warnings):
            eprint("warning:", w)
    except (OSError, axconfig.ConfigError) as e:
        eprint("cannot load %s / %s: %s" % (args.kconfig, args.config, e))
        return 1
    tty = sys.stdin.isatty() and sys.stdout.isatty()
    if args.list or not tty:
        if not args.list:
            eprint("no tty, using list mode (read-only, nothing written)")
        list_mode(cfg)
        return 0
    try:
        result = run_curses(cfg, args.config)
    except Exception as e:  # curses init failures (e.g. TERM=dumb)
        eprint("curses UI failed (%s: %s); try --list" % (type(e).__name__, e))
        return 1
    print(result)
    return 0


if __name__ == "__main__":
    sys.exit(main())
