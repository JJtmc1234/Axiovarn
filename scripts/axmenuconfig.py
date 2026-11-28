#!/usr/bin/env python3
"""axmenuconfig: curses menu UI for the Prometheus Kconfig subset.

Usage: axmenuconfig.py [--config .config] [--kconfig Kconfig] [--list]

Python 3 standard library only. The parser/evaluator is scripts/axconfig.py
(owner L02-W03); this file only presents and edits what that API exposes:
  axconfig.load(kconfig_path, config_path) -> Config
  Config.root, Config.value(name), Config.visible(node), Config.editable(node),
  Config.set(name, value), Config.save(path), Config.modified
Node fields: kind ("menu"|"config"|"comment"), name, prompt, type, help, children.

No tty on stdin or stdout (or --list): prints a readable list of the visible
options and exits 0 without prompting and without writing anything.
Exit codes: 0 ok (saved or quit), 1 error (message on stderr), 2 bad usage.
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def eprint(*a):
    print("axmenuconfig:", *a, file=sys.stderr)


def fmt_value(cfg, node):
    v = cfg.value(node.name)
    if node.type == "bool":
        return "[*]" if v else "[ ]"
    if node.type == "string":
        return '("%s")' % v
    return "(%s)" % v


def visible_items(cfg, menu):
    """Children of `menu` shown to the user, in file order."""
    out = []
    for n in menu.children:
        if n.kind == "comment":
            out.append(n)
        elif n.kind == "menu":
            out.append(n)
        elif n.kind == "config" and cfg.visible(n):
            out.append(n)
    return out


def item_label(cfg, n):
    if n.kind == "comment":
        return "*** %s ***" % n.prompt
    if n.kind == "menu":
        return "%s  --->" % n.prompt
    ro = "" if cfg.editable(n) else " (forced)"
    return "%s %s%s" % (fmt_value(cfg, n), n.prompt or n.name, ro)


# ---------------------------------------------------------------- list mode
def list_mode(cfg, out=None):
    out = out or sys.stdout

    def walk(menu, depth):
        for n in visible_items(cfg, menu):
            pad = "  " * depth
            if n.kind == "menu":
                print("%s== %s ==" % (pad, n.prompt), file=out)
                walk(n, depth + 1)
            elif n.kind == "comment":
                print("%s# %s" % (pad, n.prompt), file=out)
            else:
                v = cfg.value(n.name)
                if n.type == "bool":
                    v = "y" if v else "n"
                elif n.type == "string":
                    v = '"%s"' % v
                print("%sCONFIG_%s=%s    %s" % (pad, n.name, v, n.prompt or ""), file=out)

    walk(cfg.root, 0)


# --------------------------------------------------------------- editing
def apply_key(cfg, node, key):
    """Pure-logic edit used by the curses loop (and tests).
    key: 'toggle' for bool; otherwise ('text', str) for int/string.
    Returns None on success or an error string."""
    if not cfg.editable(node):
        return "%s is forced by another option" % node.name
    try:
        if node.type == "bool" and key == "toggle":
            cfg.set(node.name, not cfg.value(node.name))
        elif isinstance(key, tuple) and key[0] == "text":
            txt = key[1]
            if node.type == "int":
                cfg.set(node.name, int(txt, 0))
            elif node.type == "string":
                cfg.set(node.name, txt)
            else:
                return "cannot type a value into a %s option" % node.type
        else:
            return "unsupported edit"
    except ValueError as e:
        return str(e)
    return None


# ------------------------------------------------------------------ curses
def run_curses(cfg, config_path):
    import curses

    def main(scr):
        curses.curs_set(0)
        try:
            curses.use_default_colors()
        except curses.error:
            pass
        stack = [(cfg.root, 0, 0)]  # (menu, selected, scroll)
        msg = ""

        def prompt(text, initial=""):
            h, w = scr.getmaxyx()
            buf = list(initial)
            curses.curs_set(1)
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
                curses.curs_set(0)

        def show_text(title, body):
            scr.erase()
            h, w = scr.getmaxyx()
            scr.addnstr(0, 0, title, w - 1, curses.A_BOLD)
            lines = body.splitlines() or ["(no help text)"]
            for i, ln in enumerate(lines[: h - 3]):
                scr.addnstr(2 + i, 0, ln, w - 1)
            scr.addnstr(h - 1, 0, "press any key", w - 1)
            scr.getch()

        while True:
            menu, sel, top = stack[-1]
            items = visible_items(cfg, menu)
            sel = max(0, min(sel, len(items) - 1))
            h, w = scr.getmaxyx()
            rows = max(1, h - 4)
            if sel < top:
                top = sel
            if sel >= top + rows:
                top = sel - rows + 1
            scr.erase()
            title = " > ".join(m.prompt or "Prometheus configuration" for m, _, _ in stack)
            scr.addnstr(0, 0, title + ("  [modified]" if cfg.modified else ""), w - 1, curses.A_BOLD)
            for i, n in enumerate(items[top: top + rows]):
                attr = curses.A_REVERSE if top + i == sel else 0
                scr.addnstr(2 + i, 0, item_label(cfg, n), w - 1, attr)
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
            elif k in (curses.KEY_LEFT, 27) and len(stack) > 1:
                stack.pop()
                continue
            elif k in (10, 13, curses.KEY_ENTER, curses.KEY_RIGHT) and cur is not None:
                if cur.kind == "menu":
                    stack[-1] = (menu, sel, top)
                    stack.append((cur, 0, 0))
                    continue
                if cur.kind == "config":
                    if cur.type == "bool":
                        msg = apply_key(cfg, cur, "toggle") or ""
                    else:
                        txt = prompt("%s = " % cur.name, str(cfg.value(cur.name)))
                        if txt is not None:
                            msg = apply_key(cfg, cur, ("text", txt)) or ""
            elif k in (ord(" "), ord("y"), ord("n")) and cur is not None and cur.kind == "config" \
                    and cur.type == "bool":
                want = {ord("y"): True, ord("n"): False}.get(k, not cfg.value(cur.name))
                if want != cfg.value(cur.name):
                    msg = apply_key(cfg, cur, "toggle") or ""
            elif k == ord("?") and cur is not None and cur.kind == "config":
                show_text("CONFIG_%s" % cur.name, cur.help or "")
            elif k == ord("s"):
                cfg.save(config_path)
                msg = "saved %s" % config_path
            elif k == ord("q"):
                if cfg.modified:
                    ans = prompt("Unsaved changes. s=save d=discard c=cancel: ")
                    if ans and ans.strip().lower().startswith("s"):
                        cfg.save(config_path)
                        return "saved %s" % config_path
                    if ans and ans.strip().lower().startswith("d"):
                        return "discarded changes"
                    continue
                return "no changes"
            stack[-1] = (menu, sel, top)

    return curses.wrapper(main)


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
        cfg = axconfig.load(args.kconfig, args.config)
    except (OSError, getattr(axconfig, "KconfigError", Exception)) as e:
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
